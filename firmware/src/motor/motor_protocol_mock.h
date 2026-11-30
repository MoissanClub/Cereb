// Project Cereb -- Phase 1 stand-in MotorProtocol (docs/architecture.md §§ 6.3, 7). No
// hardware required: generates a slow per-joint sine sweep so paired_mesh.cpp and
// web_gateway.cpp have real (if fake) position data to stream and display before the
// AHC126 buffer ICs and real motors are available. Swapped for the real implementations
// behind the same MotorProtocol interface in Phase 2 -- the wireless/web code should need
// no changes at all at that point.
#pragma once

#include "motor_bus.h"

class MockMotorProtocol : public MotorProtocol {
 public:
  bool begin(uint32_t baud_rate) override;
  bool ping(uint8_t motor_id) override;
  bool readPosition(uint8_t motor_id, int16_t &out_position) override;
  bool writePosition(uint8_t motor_id, int16_t position) override;
  bool setTorqueEnabled(uint8_t motor_id, bool enable) override;
  bool readLoad(uint8_t motor_id, uint16_t &out_load, uint16_t &out_speed) override;
  bool setTorqueLimit(uint8_t motor_id, uint16_t limit) override;

  // Not part of MotorProtocol -- lets web_gateway.cpp show the last-applied value for bench
  // validation, since Mock has no real actuator to visibly confirm it against.
  uint16_t lastTorqueLimit(uint8_t motor_id) const;

 private:
  static constexpr int kMaxMockMotors = CEREB_MAX_JOINTS;
  int16_t  goal_position_[kMaxMockMotors] = {0};
  bool     torque_enabled_[kMaxMockMotors] = {false};
  uint16_t torque_limit_[kMaxMockMotors] = {0};
  uint32_t begin_time_ms_ = 0;
};
