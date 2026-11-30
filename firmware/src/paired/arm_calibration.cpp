#include "arm_calibration.h"

#include <cmath>

namespace arm_calibration {

float normalize(const JointCalibration &cal, int32_t raw) {
  const float min_ = static_cast<float>(cal.range_min), max_ = static_cast<float>(cal.range_max);
  float bounded = static_cast<float>(raw);
  if (bounded < min_) bounded = min_;
  if (bounded > max_) bounded = max_;
  if (cal.mode == NormMode::kRangeM100To100) return ((bounded - min_) / (max_ - min_)) * 200.0f - 100.0f;
  return ((bounded - min_) / (max_ - min_)) * 100.0f;
}

int32_t unnormalize(const JointCalibration &cal, float normalized) {
  const float min_ = static_cast<float>(cal.range_min), max_ = static_cast<float>(cal.range_max);
  if (cal.mode == NormMode::kRangeM100To100) {
    float bounded = normalized < -100.0f ? -100.0f : (normalized > 100.0f ? 100.0f : normalized);
    return static_cast<int32_t>(((bounded + 100.0f) / 200.0f) * (max_ - min_) + min_);
  }
  float bounded = normalized < 0.0f ? 0.0f : (normalized > 100.0f ? 100.0f : normalized);
  return static_cast<int32_t>((bounded / 100.0f) * (max_ - min_) + min_);
}

bool isCalibrated(const JointCalibration &cal, bool full_turn_ok) {
  if (cal.range_max <= cal.range_min) return false;
  return full_turn_ok || !(cal.range_min == 0 && cal.range_max == 4095);
}

int16_t toWire(float normalized) {
  float scaled = std::round(normalized * 100.0f);
  if (scaled > 32767.0f) scaled = 32767.0f;
  if (scaled < -32768.0f) scaled = -32768.0f;
  return static_cast<int16_t>(scaled);
}

float fromWire(int16_t wire) { return static_cast<float>(wire) / 100.0f; }

}  // namespace arm_calibration
