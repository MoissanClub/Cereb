// Project Cereb -- the motor side of paired mode (docs/architecture.md §6.5). PairedMesh owns
// the radio (pairing, pose/feedback streams); a PairedArm owns the arm and speaks only
// lerobot-normalized joint values (arm_calibration.h), so a leader's pose means the same thing
// on any follower regardless of each arm's own calibrated range.
//
// Every method does bus I/O, so call them only from loop() context -- never from the ESP-NOW
// receive callback.
#pragma once

#include <Arduino.h>

class PairedArm {
 public:
  virtual ~PairedArm() = default;

  // Brings up the bus and reads the arm's calibration. False if the arm is unusable (no answer,
  // or an uncalibrated joint); the reason has been printed.
  virtual bool begin(uint32_t baud_rate) = 0;
  virtual bool ready() const = 0;
  // Reads the calibration again, quietly, for an arm that wasn't ready (servo power came on
  // after the board booted, say). True once it's ready.
  virtual bool retry() = 0;
  // The arm stopped answering mid-run: not ready until a retry() succeeds.
  virtual void markLost() = 0;
  virtual uint8_t jointCount() const = 0;

  // Leader: torque off on every joint, so the operator can move the arm by hand.
  virtual bool makePassive() = 0;
  // Leader: present pose, normalized.
  virtual bool readPose(float out_normalized[]) = 0;

  // Follower: configure the servos like lerobot's SO follower, set each goal to its present
  // position, then enable torque -- so nothing jumps. Starts a soft start (see writeGoal()).
  virtual bool engage() = 0;
  // Follower: command a normalized pose. Right after engage() each joint moves toward it at a
  // capped speed until all joints have caught up; after that it tracks directly.
  virtual bool writeGoal(const float normalized[]) = 0;
  virtual bool softStarting() const = 0;
  // Follower: present position (normalized), signed load and speed (raw servo units; the sign is
  // the direction).
  virtual bool readState(float out_normalized[], int16_t out_load[], int16_t out_speed[]) = 0;

  // Host-PC torque feedback (docs/architecture.md §4.1), applied on a leader.
  virtual void setTorque(uint8_t joint, bool enable, uint16_t limit) = 0;

  // Read-only diagnostics for the "check" serial command.
  virtual void printCheck() = 0;

  // Servo error flags (STS status byte: overload, overheat, voltage, ...) seen in replies since
  // the last call, OR-ed together; cleared by the call. A flagged reply's data is still used.
  virtual uint8_t takeServoErrors() { return 0; }
};
