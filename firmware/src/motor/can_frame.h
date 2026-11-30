// Project Cereb -- one classic CAN frame (docs/roadmap.md, CAN bus support). Its own header, with
// no Arduino.h, so the dependency-free code that handles frames (transport/slcan.h) can be checked
// on the host by firmware/test/run_native.sh.
#pragma once

#include <cstdint>

struct CanFrame {
  uint32_t id = 0;         // 11-bit (standard) or 29-bit (extended)
  bool     extended = false;
  bool     rtr = false;    // remote frame: len is the requested length, no data sent
  uint8_t  len = 0;        // 0-8
  uint8_t  data[8] = {0};
};
