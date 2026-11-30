// Project Cereb -- shared low-level transport for the half-duplex UART motor bus
// (docs/architecture.md §§ 2.3, 6.3) both Feetech STS and Dynamixel Protocol 2.0 ride: the
// single-wire, AHC126-buffered TTL bus, or RS-485 through the v2 carriers' SP3485, whose DE and
// RE_N play the same two gate roles (uart_bus.h picks which). Internal to the two MotorProtocol implementations that use it
// (motor_protocol_feetech.cpp, motor_protocol_dynamixel.cpp) -- not part of the public
// MotorProtocol interface (motor_bus.h), so adding a third protocol family can reuse this or
// not without affecting anything else, per motor_bus.h's own stated extensibility goal.
//
// Validated on hardware (breadboard bring-up, real STS3215, docs/architecture.md §6.5/7): the
// RX-side buffer (2OE, PIN_MOTOR_BUS_RX_ENABLE) is driven complementary to the TX-side buffer
// (1OE, PIN_MOTOR_BUS_DIR) -- enabled only once transmission finishes, not permanently tied to
// 3.3V. An earlier revision hardwired 2OE to 3.3V (RX always enabled), which caused our own
// transmitted bytes to echo straight back on Serial1 during transmission; discarding exactly
// `request_len` bytes before trusting the rest as the real reply worked for well-spaced
// requests but was confirmed fragile under rapid back-to-back ones (e.g. a GUI's live position
// polling), where the software timing used to detect "transmission finished" could be
// interrupted mid-cycle by a new request and permanently misalign the byte accounting. Gating
// RX off during transmission at the hardware level removes the echo -- and that whole class of
// bug -- entirely.
#pragma once

#include "config.h"

#include <Arduino.h>

#include <cstddef>
#include <cstdint>

class HalfDuplexBus {
 public:
  bool begin(uint32_t baud_rate);

  // Stops the UART and frees its pins (bus_scan.cpp starts the bus only for the length of a
  // scan in Configuration Mode, where a running bus UART has upset the SoftAP before).
  void end();

  // Sends `request`, then reads exactly `response_len` bytes into `out_response` (no echo to
  // discard first -- see class comment). The whole transaction (write + response) shares one
  // `timeout_us` deadline. Returns false -- fail safe, matching MotorProtocol's existing
  // convention -- if the full exchange doesn't complete in time.
  bool transact(const uint8_t *request, size_t request_len, uint8_t *out_response,
                size_t response_len, uint32_t timeout_us);

  // Sends `request` and returns as soon as it is on the wire, for instructions no servo
  // answers (e.g. a Dynamixel/Feetech broadcast sync_write).
  void send(const uint8_t *request, size_t request_len);

  // Same idea, for callers that do NOT know the reply length in advance (V2's wired/wireless
  // node modes, docs/architecture.md §6.5 -- a protocol-agnostic relay has no idea how many
  // bytes a given instruction's reply carries, unlike the structured Feetech/Dynamixel
  // implementations above). Collects whatever arrives until either `quiet_gap_us` passes with
  // no new byte (taken as "the reply is done"), `out_capacity` fills, or `overall_timeout_us`
  // elapses. Returns the number of response bytes actually collected -- 0 is not necessarily an
  // error, some instructions have no reply.
  //
  // `first_byte_timeout_us` ends the wait early when no reply has started at all: 0 returns as
  // soon as the request is sent, for instructions no servo answers (see node_mode.cpp's
  // expectsReply()).
  //
  // `is_complete`, if given, is asked after each byte whether the reply is whole (e.g. every
  // expected status packet has arrived); true returns at once, without waiting out the gap.
  using ReplyCompleteFn = bool (*)(const uint8_t *buf, size_t len, void *ctx);
  size_t transactVariable(const uint8_t *request, size_t request_len, uint8_t *out_response,
                          size_t out_capacity, uint32_t overall_timeout_us, uint32_t quiet_gap_us,
                          uint32_t first_byte_timeout_us, ReplyCompleteFn is_complete = nullptr,
                          void *ctx = nullptr);

 private:
  // The board has no direction / RX-gate GPIO and switches the bus by itself (config.h).
  static constexpr bool kBoardSwitchesDirection = PIN_MOTOR_BUS_DIR < 0;

  bool beginUart(uint32_t baud_rate);
  void sendRequest(const uint8_t *data, size_t len);
  HardwareSerial *serial_ = nullptr;
  portMUX_TYPE    turnaround_mux_ = portMUX_INITIALIZER_UNLOCKED;
};
