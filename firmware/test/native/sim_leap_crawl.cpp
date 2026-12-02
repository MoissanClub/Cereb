// Native driver for host/tests/reference/compare_leap_crawl.py: runs
// firmware/src/motor/leap_crawl_gait.cpp through the same timeline action_tool.cpp uses (32-step
// ramp, 30 s of crawl at 50 Hz, 1.5 s to the standing pose), printing the 16 goal ticks per step.
#include <cstdio>
#include <cstdlib>
#include <string>

#include "leap_crawl_gait.h"

using namespace leap_crawl;

static void print_ticks(const char *phase, const float rad[kJoints]) {
  std::printf("%s", phase);
  for (int j = 0; j < kJoints; j++) std::printf(" %d", radToTicks(rad[j]));
  std::printf("\n");
}

int main(int argc, char **argv) {
  // argv[1]: "sync" or "wave". argv[2..17]: start pose (ticks), as read from the hand.
  const bool synchronized = argc > 1 && std::string(argv[1]) == "sync";
  int32_t start_ticks[kJoints];
  for (int j = 0; j < kJoints; j++) start_ticks[j] = argc > 2 + j ? std::atoi(argv[2 + j]) : 2048;

  const float dt = 1.0f / kControlHz;
  const float max_step = kMaxSlewDegPerS * (3.14159265358979f / 180.0f) * dt;
  float pos[kJoints], open[kJoints], step[kJoints], target[kJoints], deg[kJoints];
  for (int j = 0; j < kJoints; j++) pos[j] = ticksToRad(start_ticks[j]);
  openPoseRealRad(open);
  for (int j = 0; j < kJoints; j++) step[j] = (open[j] - pos[j]) / 32.0f;
  for (int i = 0; i < 32; i++) {
    for (int j = 0; j < kJoints; j++) pos[j] += step[j];
    print_ticks("ramp", pos);
  }
  const int crawl_steps = static_cast<int>(30.0f * kControlHz);
  for (int k = 0; k < crawl_steps; k++) {
    poseDeg((k * dt) / kCyclePeriodS, synchronized, deg);
    allegroDegToRealRad(deg, target);
    slewLimit(pos, target, max_step);
    print_ticks("crawl", pos);
  }
  standPoseDeg(deg);
  allegroDegToRealRad(deg, target);
  for (int k = 0; k < static_cast<int>(1.5f * kControlHz); k++) {
    slewLimit(pos, target, max_step);
    print_ticks("stand", pos);
  }
  return 0;
}
