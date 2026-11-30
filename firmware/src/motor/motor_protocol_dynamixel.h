// Project Cereb -- Dynamixel Protocol 2.0 MotorProtocol implementation (docs/architecture.md
// section 6.3). Packet framing/CRC/byte-stuffing is natively tested
// (host/protocol_tests/test_packets.cpp); the register map and half-duplex bus transactions
// are implemented but NOT validated against real hardware -- Phase 2 is blocked on the
// AHC126 buffer IC arriving (section 7). See motor_protocol_dynamixel.cpp for specifics.
#pragma once

#include "motor_bus.h"

class DynamixelP2Protocol : public MotorProtocol {
 public:
  bool begin(uint32_t baud_rate) override;
  bool ping(uint8_t motor_id) override;
  bool readPosition(uint8_t motor_id, int16_t &out_position) override;
  bool writePosition(uint8_t motor_id, int16_t position) override;
  bool setTorqueEnabled(uint8_t motor_id, bool enable) override;
  bool readLoad(uint8_t motor_id, uint16_t &out_load, uint16_t &out_speed) override;
  bool setTorqueLimit(uint8_t motor_id, uint16_t limit) override;
};
