// Project Cereb -- PairedArm with no hardware, for bench-testing pairing and the pose/feedback
// streams (device_type MOCK). The pose is a slow sine sweep per joint; goals are just recorded.
#pragma once

#include "paired_arm.h"

class MockArm : public PairedArm {
 public:
  static constexpr uint8_t kJoints = 6;
  bool begin(uint32_t) override { return true; }
  bool ready() const override { return true; }
  bool retry() override { return true; }
  void markLost() override {}
  uint8_t jointCount() const override { return kJoints; }
  bool makePassive() override { return true; }
  bool readPose(float out_normalized[]) override;
  bool engage() override { return true; }
  bool writeGoal(const float normalized[]) override;
  bool softStarting() const override { return false; }
  bool readState(float out_normalized[], int16_t out_load[], int16_t out_speed[]) override;
  void setTorque(uint8_t, bool, uint16_t) override {}
  void printCheck() override;

 private:
  float goal_[kJoints] = {0};
};
