#include "motor_protocol_mock.h"

#include <math.h>

bool MockMotorProtocol::begin(uint32_t baud_rate) {
  (void)baud_rate;
  begin_time_ms_ = millis();
  return true;
}

bool MockMotorProtocol::ping(uint8_t motor_id) {
  return motor_id < kMaxMockMotors;
}

bool MockMotorProtocol::readPosition(uint8_t motor_id, int16_t &out_position) {
  if (motor_id >= kMaxMockMotors) return false;
  // Slow sine sweep superimposed on the last commanded goal: simulates a human slowly
  // moving a leader joint through a repeating test motion when nothing has been written
  // yet (goal_position_ stays at its initial 0), and a follower's motor settling near its
  // last commanded goal (with a touch of simulated motion/noise) once something has been
  // written via writePosition().
  float elapsed_s = (millis() - begin_time_ms_) / 1000.0f;
  float phase = elapsed_s * 0.1f * 2.0f * PI + motor_id * 0.3f;  // stagger joints a bit
  int16_t sine_component = static_cast<int16_t>(500.0f * sinf(phase));
  out_position = goal_position_[motor_id] + sine_component;
  return true;
}

bool MockMotorProtocol::writePosition(uint8_t motor_id, int16_t position) {
  if (motor_id >= kMaxMockMotors) return false;
  goal_position_[motor_id] = position;
  return true;
}

bool MockMotorProtocol::setTorqueEnabled(uint8_t motor_id, bool enable) {
  if (motor_id >= kMaxMockMotors) return false;
  torque_enabled_[motor_id] = enable;
  return true;
}

bool MockMotorProtocol::readLoad(uint8_t motor_id, uint16_t &out_load, uint16_t &out_speed) {
  if (motor_id >= kMaxMockMotors) return false;
  // No real actuator to report load/speed from -- derive a plausible, visibly time-varying
  // 0-1000 pattern from the same sine motion readPosition() already simulates, so the
  // feedback/torque-limit pipeline (paired_mesh.cpp, the Host PC bridge) has something real
  // to exercise end-to-end before Phase 2 hardware exists.
  float elapsed_s = (millis() - begin_time_ms_) / 1000.0f;
  float phase = elapsed_s * 0.1f * 2.0f * PI + motor_id * 0.3f;
  out_load = static_cast<uint16_t>(500.0f + 500.0f * sinf(phase));   // 0-1000, Present_Load-like
  out_speed = static_cast<uint16_t>(500.0f * fabsf(cosf(phase)));    // 0-500, Present_Velocity-like
  return true;
}

bool MockMotorProtocol::setTorqueLimit(uint8_t motor_id, uint16_t limit) {
  if (motor_id >= kMaxMockMotors) return false;
  torque_limit_[motor_id] = limit;  // no real actuator to apply it to -- just recorded
  return true;
}

uint16_t MockMotorProtocol::lastTorqueLimit(uint8_t motor_id) const {
  return motor_id < kMaxMockMotors ? torque_limit_[motor_id] : 0;
}
