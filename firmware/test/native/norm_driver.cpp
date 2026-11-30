// Native driver for compare_paired.py. Reads "min max mode" lines (mode 0 = -100..100,
// 1 = 0..100) from stdin and prints, for every raw value 0..4095: raw normalized wire.
// With "chain" as argv[1], instead reads pairs of joint calibrations (leader, follower) and
// prints raw_leader follower_goal, running the full leader -> wire -> follower path.
#include <cstdio>
#include <cstring>

#include "arm_calibration.h"

using namespace arm_calibration;

int main(int argc, char **argv) {
  bool chain = argc > 1 && std::strcmp(argv[1], "chain") == 0;
  int a, b, m, c, d, n;
  while (true) {
    if (!chain) {
      if (std::scanf("%d %d %d", &a, &b, &m) != 3) break;
      JointCalibration cal{a, b, m ? NormMode::kRange0To100 : NormMode::kRangeM100To100};
      for (int raw = 0; raw < 4096; raw++) {
        float norm = normalize(cal, raw);
        std::printf("%d %.6f %d %d\n", raw, norm, toWire(norm), unnormalize(cal, norm));
      }
    } else {
      if (std::scanf("%d %d %d %d %d %d", &a, &b, &m, &c, &d, &n) != 6) break;
      JointCalibration leader{a, b, m ? NormMode::kRange0To100 : NormMode::kRangeM100To100};
      JointCalibration follower{c, d, n ? NormMode::kRange0To100 : NormMode::kRangeM100To100};
      for (int raw = 0; raw < 4096; raw++)
        std::printf("%d %d\n", raw, unnormalize(follower, fromWire(toWire(normalize(leader, raw)))));
    }
    std::printf("END\n");
  }
  return 0;
}
