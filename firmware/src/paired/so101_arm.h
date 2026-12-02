// Project Cereb -- PairedArm for the SO-101 (six Feetech STS3215 servos, IDs 1-6), matching
// lerobot's SOLeader / SOFollower (lerobot/teleoperators/so_leader, lerobot/robots/so_follower).
//
// Calibration is lerobot's own: lerobot-calibrate writes each joint's range into the servo's
// Min_Position_Limit / Max_Position_Limit, so begin() reads it back from the servos -- no file
// on the node, and it stays in step with the lerobot calibration JSON on the PC.
#pragma once

#include "../motor/half_duplex_bus.h"
#include "arm_calibration.h"
#include "paired_arm.h"

class So101Arm : public PairedArm {
 public:
  static constexpr uint8_t kJoints = 6;

  bool begin(uint32_t baud_rate) override;
  bool ready() const override { return ready_; }
  bool retry() override { return ready_ = readCalibration(false); }
  void markLost() override { ready_ = false; }
  uint8_t jointCount() const override { return kJoints; }

  bool makePassive() override;
  bool readPose(float out_normalized[]) override;

  bool engage() override;
  bool writeGoal(const float normalized[]) override;
  bool softStarting() const override { return soft_start_; }
  bool readState(float out_normalized[], int16_t out_load[], int16_t out_speed[]) override;

  void setTorque(uint8_t joint, bool enable, uint16_t limit) override;

  // For the dashboard's teach and replay (motor/teach_replay.h), in Configuration Mode: closes
  // the bus UART again (as bus_scan.cpp does), and starts another soft start toward the next
  // goal (a replay going back to its first pose).
  void end() {
    bus_.end();
    ready_ = false;
  }
  void restartSoftStart() { soft_start_ = true; }
  void printCheck() override;
  uint8_t takeServoErrors() override {
    uint8_t e = servo_errors_;
    servo_errors_ = 0;
    return e;
  }

 private:
  bool readCalibration(bool verbose = true);
  bool syncRead(uint8_t addr, uint8_t len, const uint8_t **out_data, uint8_t *reply_buf, size_t cap);
  void syncWrite(uint8_t addr, uint8_t len, const uint16_t *values);
  void syncWriteAll(uint8_t addr, uint8_t len, uint16_t value);
  void writeOne(uint8_t id, uint8_t addr, uint8_t len, uint16_t value);
  bool readPresentTicks(int32_t out_ticks[]);

  HalfDuplexBus bus_;
  arm_calibration::JointCalibration cal_[kJoints];
  bool ready_ = false;
  bool soft_start_ = false;
  uint8_t servo_errors_ = 0;
  int32_t last_goal_[kJoints] = {0};
};
