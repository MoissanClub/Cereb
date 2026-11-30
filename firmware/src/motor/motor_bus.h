// Project Cereb -- abstract motor protocol interface. See docs/architecture.md §6.3.
//
// Nothing in paired_mesh.cpp, web_gateway.cpp, or device_profile.cpp is aware of which
// concrete protocol is active -- they only ever call through this interface. Adding a new
// device that uses an already-supported protocol needs zero changes here; adding a
// genuinely new motor protocol family means a new class implementing this interface, in
// its own file pair, and nothing else in the codebase changes.
#pragma once

#include <Arduino.h>

#include "config.h"

class MotorProtocol {
 public:
  virtual bool begin(uint32_t baud_rate) = 0;
  virtual bool ping(uint8_t motor_id) = 0;
  virtual bool readPosition(uint8_t motor_id, int16_t &out_position) = 0;
  virtual bool writePosition(uint8_t motor_id, int16_t position) = 0;
  virtual bool setTorqueEnabled(uint8_t motor_id, bool enable) = 0;
  // Present_Load/Present_Velocity-style telemetry (docs/architecture.md §4.1), 0-1000 range
  // matching Feetech/Dynamixel convention -- feeds PairedFeedbackPacket on a Follower.
  virtual bool readLoad(uint8_t motor_id, uint16_t &out_load, uint16_t &out_speed) = 0;
  // Torque limit, 0-1000 range, same convention as readLoad.
  virtual bool setTorqueLimit(uint8_t motor_id, uint16_t limit) = 0;
  virtual ~MotorProtocol() = default;
};

// Selected at boot from the active device profile's motor_protocol field (device_profile.h).
MotorProtocol *createMotorProtocol(MotorProtocolType type);
