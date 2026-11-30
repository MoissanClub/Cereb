#include "mock_arm.h"

#include <math.h>
#include "cereb_log.h"

bool MockArm::readPose(float out_normalized[]) {
  float t = millis() / 1000.0f;
  for (uint8_t j = 0; j < kJoints; j++) out_normalized[j] = 50.0f * sinf(0.5f * t + j);
  return true;
}

bool MockArm::writeGoal(const float normalized[]) {
  for (uint8_t j = 0; j < kJoints; j++) goal_[j] = normalized[j];
  return true;
}

bool MockArm::readState(float out_normalized[], int16_t out_load[], int16_t out_speed[]) {
  for (uint8_t j = 0; j < kJoints; j++) {
    out_normalized[j] = goal_[j];
    out_load[j] = 0;
    out_speed[j] = 0;
  }
  return true;
}

void MockArm::printCheck() { Log.println("[paired_arm] mock arm (no hardware)"); }
