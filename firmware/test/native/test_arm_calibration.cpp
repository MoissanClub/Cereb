// Native test for arm_calibration::isCalibrated(): the factory range 0..4095 is refused, except
// on a full-turn joint (SO-101 wrist_roll as lerobot calibrated it before 2026-04-21).
#include <cstdio>

#include "arm_calibration.h"

using arm_calibration::JointCalibration;
using arm_calibration::isCalibrated;

static int failures = 0;

static void check(bool got, bool want, const char *what) {
  if (got != want) {
    std::printf("FAIL %s: got %d, want %d\n", what, got, want);
    failures++;
  }
}

int main() {
  JointCalibration recorded{1024, 3000};
  JointCalibration factory{0, 4095};
  JointCalibration empty{2048, 2048};
  JointCalibration reversed{3000, 1000};

  check(isCalibrated(recorded), true, "recorded range");
  check(isCalibrated(factory), false, "factory range, normal joint");
  check(isCalibrated(empty), false, "max == min");
  check(isCalibrated(reversed), false, "max < min");

  check(isCalibrated(recorded, true), true, "recorded range, full-turn joint");
  check(isCalibrated(factory, true), true, "factory range, full-turn joint");
  check(isCalibrated(empty, true), false, "max == min, full-turn joint");
  check(isCalibrated(reversed, true), false, "max < min, full-turn joint");

  // A full-turn wrist maps 0..4095 onto -100..100, as lerobot did.
  float mid = arm_calibration::normalize(factory, 2048);
  check(mid > -0.1f && mid < 0.1f, true, "full turn: 2048 ~ 0");

  if (failures) return 1;
  std::printf("test_arm_calibration: all passed\n");
  return 0;
}
