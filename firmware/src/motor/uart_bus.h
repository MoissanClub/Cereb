// Project Cereb -- which UART motor bus the half-duplex direction gates drive: TTL through the
// 74AHC126 (every board) or RS-485 through the SP3485 (CEREB_HAS_RS485 boards, the v2 carriers).
// Both buses share UART_TX/UART_RX and speak the same servo protocols, so the only difference is
// which pins turn the bus around:
//
//                 transmit gate (on while sending)   receive gate (open while listening)
//   TTL           TTL_TXEN, 1OE    active high       TTL_RXEN, 2OE      active high
//   RS-485        RS485_DE         active high       RS485_RE_N         active low
//
// Only one bus may drive UART_RX, so initGates() for one bus turns the other one off.
// HalfDuplexBus and wired mode switch direction through these calls instead of naming pins.
//
// The selection is global, like the UART itself: main.cpp sets it from the settings' motor bus
// at boot, before anything begins the bus. A board that switches direction itself
// (PIN_MOTOR_BUS_DIR -1, the Waveshare HAT) has no gates: every call here does nothing there.
#pragma once

#include <cstdint>

namespace uart_bus {

enum class Kind : uint8_t { kTtl, kRs485 };

// Picks the bus every later initGates() and gate call uses. False (and TTL kept) for RS-485 on a
// board without it.
bool select(Kind kind);
Kind selected();

// Takes the gate pins for the selected bus: transmit gate off, receive gate open, the other bus
// off. Called by the bus's begin().
void initGates();

// Hands every gate pin back to the board's pull resistors (all buses off, as at power-up on the
// v2 carriers). The RS-485 checks (rs485_check.h) call it when they finish.
void releaseGates();

// The transmit gate's GPIO: wired mode binds it to the UART's hardware RTS line. -1 when the
// board switches direction itself.
int8_t txGatePin();

void setTxGate(bool on);
void setRxGate(bool open);

}  // namespace uart_bus
