// Project Cereb -- paired-mode joint normalization (docs/architecture.md §6.5), a direct port of
// lerobot's MotorsBus._normalize() / _unnormalize() (lerobot/motors/motors_bus.py) for its
// range modes:
//   RANGE_M100_100 (SO-101 body joints): raw [range_min, range_max] <-> [-100, 100]
//   RANGE_0_100    (SO-101 gripper):     raw [range_min, range_max] <-> [0, 100]
// range_min/range_max are the arm's own lerobot calibration, which lerobot writes into each
// servo's Min_Position_Limit / Max_Position_Limit, so every node reads its arm's calibration
// straight from its servos. drive_mode is always 0 for Feetech arms in lerobot.
//
// Leader and follower each convert with their own arm's range, so one arm's normalized pose
// means the same thing on the other -- exactly lerobot-teleoperate's leader -> follower path.
//
// Dependency-free (no Arduino.h) so host/tests/reference/compare_paired.py can check it
// against lerobot's own functions natively.
#pragma once

#include <cstdint>

namespace arm_calibration {

enum class NormMode : uint8_t { kRangeM100To100, kRange0To100 };

struct JointCalibration {
  int32_t range_min = 0;
  int32_t range_max = 0;
  NormMode mode = NormMode::kRangeM100To100;
};

// lerobot _normalize(): clamps raw to [range_min, range_max] first.
float normalize(const JointCalibration &cal, int32_t raw);

// lerobot _unnormalize(): clamps to the mode's range, then int() truncation like Python's.
int32_t unnormalize(const JointCalibration &cal, float normalized);

// True if lerobot would accept this range for normalization (it rejects max == min). Cereb also
// rejects the uncalibrated factory range (0..4095), so an arm nobody calibrated isn't used --
// except with full_turn_ok, for a joint lerobot calibrated as a full turn: before 2026-04-21
// (lerobot 870b6362) its SO-100/SO-101 calibration wrote 0..4095 for wrist_roll on purpose
// instead of recording the joint's range. An arm nobody calibrated still fails on its other joints.
bool isCalibrated(const JointCalibration &cal, bool full_turn_ok = false);

// Normalized values travel in the pose/feedback packets as int16 hundredths (-10000..10000).
int16_t toWire(float normalized);
float fromWire(int16_t wire);

}  // namespace arm_calibration
