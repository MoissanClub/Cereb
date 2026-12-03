#!/usr/bin/env python3
"""Checks firmware/src/motor/leap_crawl_gait.cpp against the gait it was ported from,
leap_hand_walk.py (the project author's script, Apache-2.0, in their LEAP_Hand_API fork:
https://github.com/jrklab/LEAP_Hand_API/blob/leaphand_bringup/python/leap_hand_walk.py), tick for tick over a whole simulated run of the dashboard's crawl action: the 32-step
ramp to the open hand, 30 s of `--mode walk` at 50 Hz, then the move to hold_thumb_pose()'s
standing pose. Both gaits: --sync (LEAP_CRAWL) and the wave gait (LEAP_CRAWL_WAVE).

The Python side calls the script's own functions (build_pose_deg, _to_real_radians and the
LEAP_Hand_API helpers it uses); only the hardware is stubbed out. tools/check.sh runs this when
the script is there (LEAP_WALK_DIR, default ../LEAP_Hand_API/python) and skips it otherwise.

    python3 compare_leap_crawl.py [--leap-api /path/to/LEAP_Hand_API/python]
"""
import argparse
import os
import subprocess
import sys
import types

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, "..", "..", "..")
FW = os.path.join(ROOT, "firmware", "src")
NATIVE = os.path.join(ROOT, "firmware", "test", "native")  # the C++ drivers built below
BIN = os.path.join(ROOT, "firmware", ".pio", "test-bin")  # build output, not in git
os.makedirs(BIN, exist_ok=True)


def firmware_cycle_period_s():
    """kCyclePeriodS from leap_crawl_gait.h, so the reference runs at the same --cycle-period."""
    import re
    text = open(os.path.join(FW, "motor", "leap_crawl_gait.h")).read()
    return float(re.search(r"kCyclePeriodS\s*=\s*([0-9.]+)f", text).group(1))


def reference_ticks(leap_api, start_ticks, synchronized):
    sys.path.insert(0, leap_api)
    # leap_hand_walk imports hand_demo, which opens hardware; provide only what it needs.
    stub = types.ModuleType("hand_demo")
    stub.LeapNode = None
    stub.slew_limit = lambda current, target, max_step: current + np.clip(target - current, -max_step, max_step)
    sys.modules["hand_demo"] = stub
    import leap_hand_walk as walk
    import leap_hand_utils.leap_hand_utils as lhu
    from leap_hand_utils.dynamixel_client import _radians_to_ticks, _ticks_to_radians

    rows = []
    pos = _ticks_to_radians(start_ticks)
    init_pos = lhu.allegro_to_LEAPhand(np.zeros(16))  # the open hand: hand_demo.LeapNode's start pose
    step = (init_pos - pos) / 32
    for _ in range(32):
        pos = pos + step
        rows.append(("ramp", _radians_to_ticks(pos)))
    control_hz, cycle = 50, firmware_cycle_period_s()
    max_step = np.deg2rad(walk.MAX_SLEW_DEG_PER_S) / control_hz
    for k in range(30 * control_hz):  # run(), with time.time() replaced by a fixed 50Hz clock
        target = walk._to_real_radians(walk.build_pose_deg((k / control_hz / cycle) % 1.0,
                                                           synchronized=synchronized))
        pos = stub.slew_limit(pos, target, max_step)
        rows.append(("crawl", _radians_to_ticks(pos)))
    pose = np.zeros(16)  # hold_thumb_pose()'s target
    pose[12:16] = walk.THUMB_POSE_DEG
    for name in walk.LEG_ORDER:
        pose[walk.LEG_FINGER_SLICES[name]] = [0.0, walk.HIP_MIN_DEG, walk.KNEE_STANCE_DEG, walk.ANKLE_DEG]
    target = walk._to_real_radians(pose)
    for _ in range(int(1.5 * control_hz)):
        pos = stub.slew_limit(pos, target, max_step)
        rows.append(("stand", _radians_to_ticks(pos)))
    return rows


def firmware_ticks(start_ticks, synchronized):
    exe = os.path.join(BIN, "sim_leap_crawl")
    subprocess.run(["g++", "-std=c++17", "-O2", "-Wall", "-I", os.path.join(FW, "motor"),
                    os.path.join(NATIVE, "sim_leap_crawl.cpp"),
                    os.path.join(FW, "motor", "leap_crawl_gait.cpp"), "-o", exe], check=True)
    out = subprocess.run([exe, "sync" if synchronized else "wave"] + [str(t) for t in start_ticks],
                         check=True, capture_output=True,
                         text=True).stdout
    return [(f[0], np.array([int(x) for x in f[1:]])) for f in (line.split() for line in out.splitlines())]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--leap-api", default=os.environ.get("LEAP_WALK_DIR") or
                        os.path.join(ROOT, "..", "LEAP_Hand_API", "python"))
    args = parser.parse_args()
    ok = True
    print(f"cycle period {firmware_cycle_period_s()}s (from leap_crawl_gait.h)")
    # Two start poses: the open hand, and an arbitrary curled one (the ramp must handle both).
    starts = ([2048] * 16, [2300, 2600, 2900, 2500, 1900, 2700, 2400, 2200,
                            2048, 3000, 2800, 2600, 2900, 1700, 1500, 1400])
    for synchronized, start in [(s, st) for s in (True, False) for st in starts]:
        ref = reference_ticks(args.leap_api, start, synchronized)
        fw = firmware_ticks(start, synchronized)
        assert [r[0] for r in ref] == [f[0] for f in fw], "different step sequence"
        diff = np.array([np.abs(r[1] - f[1]) for r, f in zip(ref, fw)])
        worst = diff.max()
        print(f"{'sync' if synchronized else 'wave'} gait, start {start[:4]}...: {len(ref)} steps x 16 motors, max |tick diff| = {worst}, "
              f"steps with any diff: {(diff.max(axis=1) > 0).sum()}")
        ok &= worst <= 1  # float32 on the ESP32 vs float64 in numpy: allow 1-tick rounding
    print("PASS" if ok else "FAIL")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
