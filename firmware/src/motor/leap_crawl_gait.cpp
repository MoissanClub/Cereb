#include "leap_crawl_gait.h"

#include <cmath>

namespace leap_crawl {
namespace {

constexpr float kPi = 3.14159265358979f;
// The allegro <-> servo offset as leap_hand_walk.py applies it: 3.14159, not full-precision pi.
constexpr float kServoOffset = 3.14159f;

float ease(float s) { return (1.0f - std::cos(kPi * s)) / 2.0f; }

float wrap01(float phase) {
  phase = std::fmod(phase, 1.0f);
  return phase < 0.0f ? phase + 1.0f : phase;
}

void legTrajectoryDeg(float phase, float &hip, float &knee) {
  const float stance_start = kHipMaxDeg, stance_end = kHipMinDeg;
  phase = wrap01(phase);
  if (phase < kDutyFactor) {
    float s = phase / kDutyFactor;
    hip = stance_start + ease(s) * (stance_end - stance_start);
    knee = kKneeStanceDeg;
  } else {
    float s = (phase - kDutyFactor) / (1.0f - kDutyFactor);
    hip = stance_end + ease(s) * (stance_start - stance_end);
    knee = kKneeStanceDeg + (kKneeSwingDeg - kKneeStanceDeg) * std::sin(kPi * s);
  }
}

void setLeg(float out_deg[kJoints], int leg, float hip, float knee) {
  out_deg[leg * 4 + 0] = 0.0f;  // side joint held neutral
  out_deg[leg * 4 + 1] = hip;
  out_deg[leg * 4 + 2] = knee;
  out_deg[leg * 4 + 3] = kAnkleDeg;
}

void setThumb(float out_deg[kJoints]) {
  for (int j = 0; j < 4; j++) out_deg[12 + j] = kThumbPoseDeg[j];
}

// The range each joint is ever commanded to, in allegro degrees, before the margin.
void envelopeDeg(int joint, float &lo, float &hi) {
  if (joint >= 12) {
    lo = hi = kThumbPoseDeg[joint - 12];
    return;
  }
  switch (joint % 4) {
    case 0: lo = hi = 0.0f; break;
    case 1: lo = kHipMinDeg; hi = kHipMaxDeg; break;
    case 2: lo = kKneeStanceDeg; hi = kKneeSwingDeg; break;
    default: lo = hi = kAnkleDeg; break;
  }
}

}  // namespace

void poseDeg(float global_phase, bool synchronized, float out_deg[kJoints]) {
  setThumb(out_deg);
  for (int leg = 0; leg < 3; leg++) {  // Index, Middle, Ring
    float hip, knee;
    float leg_phase = synchronized ? global_phase : global_phase + static_cast<float>(leg) / 3.0f;
    legTrajectoryDeg(leg_phase, hip, knee);
    setLeg(out_deg, leg, hip, knee);
  }
}

void standPoseDeg(float out_deg[kJoints]) {
  setThumb(out_deg);
  for (int leg = 0; leg < 3; leg++) setLeg(out_deg, leg, kHipMinDeg, kKneeStanceDeg);
}

void allegroDegToRealRad(const float deg[kJoints], float out_rad[kJoints]) {
  for (int j = 0; j < kJoints; j++) {
    float lo, hi;
    envelopeDeg(j, lo, hi);
    lo -= kEnvelopeMarginDeg;
    hi += kEnvelopeMarginDeg;
    float d = deg[j] < lo ? lo : (deg[j] > hi ? hi : deg[j]);
    out_rad[j] = d * (kPi / 180.0f) + kServoOffset;
  }
}

void openPoseRealRad(float out_rad[kJoints]) {
  for (int j = 0; j < kJoints; j++) out_rad[j] = kServoOffset;
  out_rad[0] = out_rad[4] = out_rad[8] = 3.14f;
}

int32_t radToTicks(float rad) {
  return static_cast<int32_t>(std::lround(rad * (4096.0f / (2.0f * kPi))));
}

float ticksToRad(int32_t ticks) { return static_cast<float>(ticks) * (2.0f * kPi / 4096.0f); }

void slewLimit(float current[kJoints], const float target[kJoints], float max_step) {
  for (int j = 0; j < kJoints; j++) {
    float delta = target[j] - current[j];
    if (delta > max_step) delta = max_step;
    if (delta < -max_step) delta = -max_step;
    current[j] += delta;
  }
}

}  // namespace leap_crawl
