#include "so101_arm.h"

#include "../motor/feetech_packet.h"
#include "cereb_log.h"
#include "../system/diagnostics.h"

namespace {

using arm_calibration::NormMode;

// STS3215 control table, as lerobot's tables.py STS_SMS_SERIES_CONTROL_TABLE.
constexpr uint8_t kAddrMinPositionLimit = 9;   // 2 bytes, then Max_Position_Limit at 11
constexpr uint8_t kAddrMaxTorqueLimit = 16;    // 2 bytes
constexpr uint8_t kAddrPCoefficient = 21;      // 1 byte
constexpr uint8_t kAddrDCoefficient = 22;      // 1 byte
constexpr uint8_t kAddrICoefficient = 23;      // 1 byte
constexpr uint8_t kAddrProtectionCurrent = 28; // 2 bytes
constexpr uint8_t kAddrOperatingMode = 33;     // 1 byte
constexpr uint8_t kAddrOverloadTorque = 36;    // 1 byte
constexpr uint8_t kAddrTorqueEnable = 40;      // 1 byte
constexpr uint8_t kAddrGoalPosition = 42;      // 2 bytes, sign-magnitude bit 15
constexpr uint8_t kAddrTorqueLimit = 48;       // 2 bytes
constexpr uint8_t kAddrLock = 55;              // 1 byte: 0 = EEPROM writable
constexpr uint8_t kAddrPresentPosition = 56;   // 2 bytes, sign-magnitude bit 15; then
                                               // Present_Velocity (58, bit 15), Present_Load (60, bit 10)

constexpr uint8_t kIds[So101Arm::kJoints] = {1, 2, 3, 4, 5, 6};  // shoulder_pan .. gripper
constexpr uint8_t kGripper = 5;                                 // joint index of ID 6
constexpr uint8_t kWristRoll = 4;                               // joint index of ID 5: lerobot
                                                                // calibrated it as a full turn
                                                                // (0..4095) before 2026-04-21

constexpr uint32_t kReplyTimeoutUs = 10000;
// After each EEPROM-area write. A servo committing a changed EEPROM value answers its next
// instruction only after ~36-42ms (measured on these servos, docs/architecture.md §6.5).
constexpr uint32_t kEepromSettleMs = 50;

// Follower soft start: max goal change per control tick (50Hz) until every joint has caught up
// with the leader. 20 ticks/20ms ~= 88deg/s.
constexpr int32_t kSoftStartStepTicks = 20;

}  // namespace

bool So101Arm::begin(uint32_t baud_rate) {
  bus_.begin(baud_rate);
  for (uint8_t j = 0; j < kJoints; j++) {
    cal_[j].mode = j == kGripper ? NormMode::kRange0To100 : NormMode::kRangeM100To100;
  }
  ready_ = readCalibration();
  return ready_;
}

bool So101Arm::syncRead(uint8_t addr, uint8_t len, const uint8_t **out_data, uint8_t *reply_buf,
                        size_t cap) {
  uint8_t request[16];
  size_t request_len = feetech::buildSyncReadPacket(addr, len, kIds, kJoints, request, sizeof(request));
  const size_t reply_len = static_cast<size_t>(kJoints) * (6 + len);
  if (request_len == 0 || reply_len > cap) return false;
  for (int attempt = 0; attempt < 2; attempt++) {
    if (bus_.transact(request, request_len, reply_buf, reply_len, kReplyTimeoutUs) &&
        feetech::parseSyncReadReplies(reply_buf, reply_len, kIds, kJoints, len, out_data,
                                      &servo_errors_)) {
      return true;
    }
  }
  return false;
}

void So101Arm::syncWrite(uint8_t addr, uint8_t len, const uint16_t *values) {
  uint8_t packet[64];
  size_t n = feetech::buildSyncWritePacket(addr, len, kIds, values, kJoints, packet, sizeof(packet));
  if (n > 0) bus_.send(packet, n);
}

void So101Arm::syncWriteAll(uint8_t addr, uint8_t len, uint16_t value) {
  uint16_t values[kJoints];
  for (uint8_t j = 0; j < kJoints; j++) values[j] = value;
  syncWrite(addr, len, values);
}

void So101Arm::writeOne(uint8_t id, uint8_t addr, uint8_t len, uint16_t value) {
  uint8_t packet[16];
  size_t n = feetech::buildSyncWritePacket(addr, len, &id, &value, 1, packet, sizeof(packet));
  if (n > 0) bus_.send(packet, n);
}

bool So101Arm::readCalibration(bool verbose) {
  uint8_t reply[kJoints * 10];
  const uint8_t *data[kJoints];
  if (!syncRead(kAddrMinPositionLimit, 4, data, reply, sizeof(reply))) {
    if (verbose) {
      diag::event("SO-101: no answer reading the calibration from servos 1-6");
      Log.println("[paired_arm] SO-101: no answer reading Min/Max_Position_Limit from servos 1-6 "
                   "-- check servo power, wiring and baud rate (SO-101: 1,000,000)");
    }
    return false;
  }
  bool ok = true;
  for (uint8_t j = 0; j < kJoints; j++) {
    cal_[j].range_min = data[j][0] | (data[j][1] << 8);
    cal_[j].range_max = data[j][2] | (data[j][3] << 8);
    if (!arm_calibration::isCalibrated(cal_[j], j == kWristRoll)) {
      if (verbose)
        Log.printf("[paired_arm] SO-101 servo %u range %ld..%ld looks uncalibrated -- run "
                    "lerobot-calibrate for this arm first\n", kIds[j],
                    static_cast<long>(cal_[j].range_min), static_cast<long>(cal_[j].range_max));
      ok = false;
    }
  }
  if (ok) {
    Log.print("[paired_arm] SO-101 calibration (from servos):");
    for (uint8_t j = 0; j < kJoints; j++) {
      Log.printf(" %u:[%ld,%ld]", kIds[j], static_cast<long>(cal_[j].range_min),
                    static_cast<long>(cal_[j].range_max));
    }
    Log.println();
  }
  return ok;
}

bool So101Arm::readPresentTicks(int32_t out_ticks[]) {
  uint8_t reply[kJoints * 8];
  const uint8_t *data[kJoints];
  if (!syncRead(kAddrPresentPosition, 2, data, reply, sizeof(reply))) return false;
  for (uint8_t j = 0; j < kJoints; j++) {
    out_ticks[j] = feetech::decodeSignMagnitude(static_cast<uint16_t>(data[j][0] | (data[j][1] << 8)), 15);
  }
  return true;
}

bool So101Arm::makePassive() {
  if (!ready_) return false;
  syncWriteAll(kAddrTorqueEnable, 1, 0);
  Log.println("[paired_arm] leader: torque off (move the arm by hand)");
  return true;
}

bool So101Arm::readPose(float out_normalized[]) {
  if (!ready_) return false;
  int32_t ticks[kJoints];
  if (!readPresentTicks(ticks)) return false;
  for (uint8_t j = 0; j < kJoints; j++) out_normalized[j] = arm_calibration::normalize(cal_[j], ticks[j]);
  return true;
}

bool So101Arm::engage() {
  if (!ready_) return false;
  // lerobot SOFollower.configure(), inside bus.torque_disabled(): torque off + EEPROM unlocked.
  syncWriteAll(kAddrTorqueEnable, 1, 0);
  syncWriteAll(kAddrLock, 1, 0);
  delay(kEepromSettleMs);
  syncWriteAll(kAddrOperatingMode, 1, 0);  // position mode
  delay(kEepromSettleMs);
  syncWriteAll(kAddrPCoefficient, 1, 16);  // lerobot: lower than the default 32, less shakiness
  delay(kEepromSettleMs);
  syncWriteAll(kAddrICoefficient, 1, 0);
  delay(kEepromSettleMs);
  syncWriteAll(kAddrDCoefficient, 1, 32);
  delay(kEepromSettleMs);
  const uint8_t gripper_id = kIds[kGripper];
  writeOne(gripper_id, kAddrMaxTorqueLimit, 2, 500);   // 50% of max torque, avoids burnout
  delay(kEepromSettleMs);
  writeOne(gripper_id, kAddrProtectionCurrent, 2, 250);  // 50% of max current
  delay(kEepromSettleMs);
  writeOne(gripper_id, kAddrOverloadTorque, 1, 25);    // 25% torque when overloaded
  delay(kEepromSettleMs);

  // Goal = present position before torque comes on, so nothing jumps.
  int32_t ticks[kJoints];
  if (!readPresentTicks(ticks)) {
    Log.println("[paired_arm] follower: couldn't read positions -- torque left off");
    return false;
  }
  uint16_t goals[kJoints];
  for (uint8_t j = 0; j < kJoints; j++) {
    last_goal_[j] = ticks[j];
    goals[j] = feetech::encodeSignMagnitude(ticks[j], 15);
  }
  syncWrite(kAddrGoalPosition, 2, goals);
  syncWriteAll(kAddrTorqueEnable, 1, 1);  // lerobot enable_torque(): torque on, then EEPROM locked
  syncWriteAll(kAddrLock, 1, 1);
  soft_start_ = true;
  Log.println("[paired_arm] follower: configured like lerobot, holding position, torque on -- "
                 "soft start toward the leader");
  return true;
}

bool So101Arm::writeGoal(const float normalized[]) {
  if (!ready_) return false;
  bool caught_up = true;
  uint16_t goals[kJoints];
  for (uint8_t j = 0; j < kJoints; j++) {
    int32_t target = arm_calibration::unnormalize(cal_[j], normalized[j]);
    int32_t goal = target;
    if (soft_start_) {
      int32_t delta = target - last_goal_[j];
      if (delta > kSoftStartStepTicks) {
        goal = last_goal_[j] + kSoftStartStepTicks;
        caught_up = false;
      } else if (delta < -kSoftStartStepTicks) {
        goal = last_goal_[j] - kSoftStartStepTicks;
        caught_up = false;
      }
    }
    last_goal_[j] = goal;
    goals[j] = feetech::encodeSignMagnitude(goal, 15);
  }
  syncWrite(kAddrGoalPosition, 2, goals);
  if (soft_start_ && caught_up) {
    soft_start_ = false;
    Log.println("[paired_arm] follower: caught up with the leader -- tracking");
  }
  return true;
}

bool So101Arm::readState(float out_normalized[], int16_t out_load[], int16_t out_speed[]) {
  if (!ready_) return false;
  uint8_t reply[kJoints * 12];
  const uint8_t *data[kJoints];
  if (!syncRead(kAddrPresentPosition, 6, data, reply, sizeof(reply))) return false;
  for (uint8_t j = 0; j < kJoints; j++) {
    const uint8_t *d = data[j];
    int32_t pos = feetech::decodeSignMagnitude(static_cast<uint16_t>(d[0] | (d[1] << 8)), 15);
    int32_t speed = feetech::decodeSignMagnitude(static_cast<uint16_t>(d[2] | (d[3] << 8)), 15);
    int32_t load = feetech::decodeSignMagnitude(static_cast<uint16_t>(d[4] | (d[5] << 8)), 10);
    out_normalized[j] = arm_calibration::normalize(cal_[j], pos);
    out_speed[j] = static_cast<int16_t>(speed);  // |speed| <= 32767 (15-bit magnitude)
    out_load[j] = static_cast<int16_t>(load);    // |load| <= 1023 (10-bit magnitude)
  }
  return true;
}

void So101Arm::setTorque(uint8_t joint, bool enable, uint16_t limit) {
  if (!ready_ || joint >= kJoints) return;
  writeOne(kIds[joint], kAddrTorqueEnable, 1, enable ? 1 : 0);
  writeOne(kIds[joint], kAddrTorqueLimit, 2, limit);
}

void So101Arm::printCheck() {
  static const char *kNames[kJoints] = {"shoulder_pan", "shoulder_lift", "elbow_flex",
                                        "wrist_flex", "wrist_roll", "gripper"};
  int32_t ticks[kJoints];
  bool have_pos = readPresentTicks(ticks);
  uint8_t reply[kJoints * 7];
  const uint8_t *torque[kJoints];
  bool have_torque = syncRead(kAddrTorqueEnable, 1, torque, reply, sizeof(reply));
  Log.printf("[paired_arm] SO-101 check (%s):\n", ready_ ? "calibration OK" : "NOT READY");
  for (uint8_t j = 0; j < kJoints; j++) {
    Log.printf("[paired_arm]   id %u %-13s range [%4ld,%4ld]", kIds[j], kNames[j],
                  static_cast<long>(cal_[j].range_min), static_cast<long>(cal_[j].range_max));
    if (have_pos) {
      Log.printf("  pos %4ld (%7.2f)", static_cast<long>(ticks[j]),
                    ready_ ? arm_calibration::normalize(cal_[j], ticks[j]) : 0.0f);
    } else {
      Log.print("  pos  --");
    }
    if (have_torque) Log.printf("  torque %u", torque[j][0]);
    Log.println();
  }
}
