// Native checks of firmware/src/motor/leap_crawl_gait.cpp: the gait stays inside its own envelope
// (the clip never changes a commanded angle), the legs move as designed, and the stand pose is
// what a run ends in.
#include <cmath>
#include <cstdio>

#include "leap_crawl_gait.h"

using namespace leap_crawl;

static int failures = 0;
#define CHECK(cond, ...)                \
  do {                                  \
    if (!(cond)) {                      \
      std::printf("FAIL: " __VA_ARGS__); \
      std::printf("\n");                \
      failures++;                       \
    }                                   \
  } while (0)

static const float kPi = 3.14159265358979f;

// The clip in allegroDegToRealRad() only guards against bugs: nothing the gait asks for is cut.
static void checkUnclipped(const float deg[kJoints], const char *what, float phase) {
  float rad[kJoints];
  allegroDegToRealRad(deg, rad);
  for (int j = 0; j < kJoints; j++) {
    float back = (rad[j] - 3.14159f) * 180.0f / kPi;
    CHECK(std::fabs(back - deg[j]) < 1e-3f, "%s at phase %.3f: joint %d %.3f clipped to %.3f", what,
          phase, j, deg[j], back);
  }
}

int main() {
  float deg[kJoints];
  for (int sync = 0; sync < 2; sync++) {
    float hip_min = 1e9f, hip_max = -1e9f, knee_max = -1e9f;
    for (int k = 0; k <= 1000; k++) {
      float phase = k / 250.0f;  // four cycles
      poseDeg(phase, sync, deg);
      checkUnclipped(deg, sync ? "sync" : "wave", phase);
      for (int leg = 0; leg < 3; leg++) {
        hip_min = std::fmin(hip_min, deg[leg * 4 + 1]);
        hip_max = std::fmax(hip_max, deg[leg * 4 + 1]);
        knee_max = std::fmax(knee_max, deg[leg * 4 + 2]);
        CHECK(deg[leg * 4] == 0.0f, "side joint of leg %d moved", leg);
      }
      for (int t = 0; t < 4; t++) CHECK(deg[12 + t] == kThumbPoseDeg[t], "thumb joint %d moved", t);
      if (sync) CHECK(deg[1] == deg[5] && deg[5] == deg[9], "sync gait: legs out of step at %.3f", phase);
    }
    CHECK(std::fabs(hip_min - kHipMinDeg) < 0.01f && std::fabs(hip_max - kHipMaxDeg) < 0.01f,
          "hip range %.2f..%.2f", hip_min, hip_max);
    CHECK(std::fabs(knee_max - kKneeSwingDeg) < 0.5f, "knee peak %.2f", knee_max);
  }
  poseDeg(0.0f, false, deg);
  CHECK(deg[1] != deg[5], "wave gait: legs in step");

  standPoseDeg(deg);
  checkUnclipped(deg, "stand", 0);
  for (int leg = 0; leg < 3; leg++) CHECK(deg[leg * 4 + 1] == kHipMinDeg, "stand: leg %d hip", leg);

  // The clip does cut a wild value: 200 degrees on a hip ends at its envelope.
  float wild[kJoints] = {0}, rad[kJoints];
  standPoseDeg(wild);
  wild[1] = 200.0f;
  allegroDegToRealRad(wild, rad);
  CHECK(std::fabs((rad[1] - 3.14159f) * 180.0f / kPi - (kHipMaxDeg + kEnvelopeMarginDeg)) < 1e-3f,
        "wild hip not clipped");

  CHECK(radToTicks(ticksToRad(2048)) == 2048 && radToTicks(3.14159265f) == 2048, "tick conversion");
  if (failures == 0) std::printf("test_leap_crawl: all passed\n");
  return failures ? 1 : 0;
}
