// Project Cereb -- the firmware's text log (system/diagnostics.cpp).
//
// Log.printf()/println()/print() go to USB serial exactly as Serial's did, and a copy of the
// text goes into a small ring buffer in RTC memory that survives a crash, a watchdog reset or a
// software restart (not a power cut). After an unexpected reset, the next boot saves the end of
// the previous run's log to flash, for the diagnostics report (/api/diagnostics).
//
// Only text goes through Log. Binary traffic (wired passthrough, frames, slcan) keeps using
// Serial.write() directly, so it never lands in the log.
#pragma once

#include <Arduino.h>

class CerebLog : public Print {
 public:
  size_t write(uint8_t c) override;
  size_t write(const uint8_t *buf, size_t len) override;
  using Print::write;
};

extern CerebLog Log;
