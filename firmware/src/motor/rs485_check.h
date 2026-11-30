// Project Cereb -- Configuration Mode RS-485 checks (dashboard and USB serial; docs/roadmap.md,
// RS-485 support), for CEREB_HAS_RS485 boards. Both block the caller for about a second at most
// and return JSON. Whatever the saved motor bus, they use RS-485 while they run, then hand every
// bus gate back to the board's pull resistors.
//
// runRs485SelfTestJson(): the board alone. Driver and receiver are both turned on, so every
// byte sent comes straight back through the SP3485: UART_TX -> DI -> driver -> A/B -> receiver
// -> RO -> UART_RX. That checks both gates, their polarity, the transceiver, and that the TTL
// buffer has let go of UART_RX, with nothing on J5. The bytes do go out on A/B, but the test
// pattern never contains 0xFF 0xFF, the start of every Dynamixel and Feetech packet, so servos
// on the bus ignore it.
//
// runRs485ListenJson(): receive only, never driving A/B, for `ms` at one baud rate. It counts
// the bytes heard and how many whole self-test patterns are among them, so a second board's
// self-test shows one board receiving another's bytes (host/tests/hardware/test_rs485.py).
#pragma once

#include <Arduino.h>

// The baud rates the self-test runs when given 0: Dynamixel's factory default up to 4 Mbit/s.
// {"ok":bool,"rates":[{"baud":N,"ok":bool,"sent":N,"received":N,"mismatched":N}...],"ms":N,
//  "error":"..."(when !ok)}
String runRs485SelfTestJson(uint32_t baud);

// {"baud":N,"ms":N,"bytes":N,"patterns":N,"first":"hex of the first bytes heard"}
String runRs485ListenJson(uint32_t baud, uint32_t ms);
