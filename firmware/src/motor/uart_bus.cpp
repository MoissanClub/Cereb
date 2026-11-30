#include "uart_bus.h"

#include <Arduino.h>

#include "config.h"

namespace uart_bus {

namespace {
Kind g_kind = Kind::kTtl;
constexpr bool kNoGates = PIN_MOTOR_BUS_DIR < 0;  // the board switches direction itself

bool rs485() {
#if CEREB_HAS_RS485
  return g_kind == Kind::kRs485;
#else
  return false;
#endif
}

void driveLow(int pin) {
  pinMode(pin, OUTPUT);
  digitalWrite(pin, LOW);
}
}  // namespace

bool select(Kind kind) {
  if (kind == Kind::kRs485 && !CEREB_HAS_RS485) {
    g_kind = Kind::kTtl;
    return false;
  }
  g_kind = kind;
  return true;
}

Kind selected() { return g_kind; }

void initGates() {
  if (kNoGates) return;
#if CEREB_HAS_RS485
  if (rs485()) {
    // The 74AHC126 off both ways: its 2Y output goes Hi-Z, so only the SP3485's RO drives UART_RX.
    driveLow(PIN_MOTOR_BUS_DIR);
    driveLow(PIN_MOTOR_BUS_RX_ENABLE);
    driveLow(PIN_RS485_DE);
    driveLow(PIN_RS485_RE_N);  // receiver on
    return;
  }
  // TTL: the SP3485 back to its pull resistors (RE_N up, DE down: receiver and driver off).
  pinMode(PIN_RS485_DE, INPUT);
  pinMode(PIN_RS485_RE_N, INPUT);
#endif
  driveLow(PIN_MOTOR_BUS_DIR);
  pinMode(PIN_MOTOR_BUS_RX_ENABLE, OUTPUT);
  digitalWrite(PIN_MOTOR_BUS_RX_ENABLE, HIGH);  // RX gate open by default, closed only while sending
}

void releaseGates() {
  if (kNoGates) return;
  pinMode(PIN_MOTOR_BUS_DIR, INPUT);
  pinMode(PIN_MOTOR_BUS_RX_ENABLE, INPUT);
#if CEREB_HAS_RS485
  pinMode(PIN_RS485_DE, INPUT);
  pinMode(PIN_RS485_RE_N, INPUT);
#endif
}

int8_t txGatePin() {
  if (kNoGates) return -1;
#if CEREB_HAS_RS485
  if (rs485()) return PIN_RS485_DE;
#endif
  return PIN_MOTOR_BUS_DIR;
}

void setTxGate(bool on) {
  if (kNoGates) return;
  digitalWrite(txGatePin(), on ? HIGH : LOW);
}

void setRxGate(bool open) {
  if (kNoGates) return;
#if CEREB_HAS_RS485
  if (rs485()) {
    digitalWrite(PIN_RS485_RE_N, open ? LOW : HIGH);
    return;
  }
#endif
  digitalWrite(PIN_MOTOR_BUS_RX_ENABLE, open ? HIGH : LOW);
}

}  // namespace uart_bus
