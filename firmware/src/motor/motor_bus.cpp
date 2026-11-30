#include "motor_bus.h"

#include "motor_protocol_dynamixel.h"
#include "motor_protocol_feetech.h"
#include "motor_protocol_mock.h"

MotorProtocol *createMotorProtocol(MotorProtocolType type) {
  switch (type) {
    case PROTOCOL_DYNAMIXEL_P2:
      return new DynamixelP2Protocol();
    case PROTOCOL_FEETECH_STS:
      return new FeetechSTSProtocol();
    case PROTOCOL_MOCK:
      return new MockMotorProtocol();
    default:
      return nullptr;
  }
}
