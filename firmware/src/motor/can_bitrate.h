// Project Cereb -- CAN bit rates the firmware supports, and slcan's "Sn" codes for them
// (docs/roadmap.md, CAN bus support). Deliberately dependency-free (no Arduino.h, no hardware
// access) so this logic can be checked on the host by firmware/test/run_native.sh.
#pragma once

#include <cstddef>
#include <cstdint>

namespace can_bitrate {

// Every rate can_bus.cpp has a TWAI timing for. 1 Mbit/s is what CAN arms use (DaMiao, RobStride,
// AgileX PiPER, CubeMars).
constexpr uint32_t kSupported[] = {100000, 125000, 250000, 500000, 800000, 1000000};
constexpr size_t kSupportedCount = sizeof(kSupported) / sizeof(kSupported[0]);

inline bool isSupported(uint32_t bps) {
  for (size_t i = 0; i < kSupportedCount; i++)
    if (kSupported[i] == bps) return true;
  return false;
}

// slcan "Sn" command: S0 10k, S1 20k, S2 50k, S3 100k, S4 125k, S5 250k, S6 500k, S7 800k, S8 1M.
// Returns the bit rate for code '0'..'8', or 0 for anything else. S0-S2 are valid slcan codes
// but not supported here (isSupported() is false for them).
inline uint32_t fromSlcanCode(char code) {
  static const uint32_t kRates[] = {10000, 20000, 50000, 100000, 125000,
                                    250000, 500000, 800000, 1000000};
  return (code >= '0' && code <= '8') ? kRates[code - '0'] : 0;
}

}  // namespace can_bitrate
