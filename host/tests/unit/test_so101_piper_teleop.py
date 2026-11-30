#!/usr/bin/env python3
"""Unit test of cereb.tools.so101_piper_teleop's joint mapping, no arms: the SO-101 -> PiPER
mapping with its signs, offsets and clamps, the gripper, and the per-cycle speed limit.

    PYTHONPATH=host python3 host/tests/unit/test_so101_piper_teleop.py
"""
import copy
import sys

from cereb.tools.so101_piper_teleop import DEFAULT_MAPPING, map_pose, step_towards

failures = 0


def expect(cond, what):
    global failures
    print(("ok:   " if cond else "FAIL: ") + what)
    failures += 0 if cond else 1


def close(a, b):
    return all(abs(x - y) < 1e-9 for x, y in zip(a, b))


leader = {"shoulder_pan": 10.0, "shoulder_lift": 20.0, "elbow_flex": -30.0, "wrist_flex": 5.0,
          "wrist_roll": -40.0, "gripper": 50.0}
m = copy.deepcopy(DEFAULT_MAPPING)
joints, mm, clamped = map_pose(m, leader)
expect(close(joints, [10, 20, -30, 0, 5, -40]) and not clamped, "identity mapping, J4 held at 0")
expect(abs(mm - 35.0) < 1e-9, "gripper 50% -> 35 mm of 0-70")

m["joints"]["J1"].update(sign=-1, offset=5.0)
m["joints"]["J3"].update(scale=2.0)
joints, _, _ = map_pose(m, leader)
expect(abs(joints[0] - (-5.0)) < 1e-9, "sign and offset: -1 * 10 + 5 = -5")
expect(abs(joints[2] - (-60.0)) < 1e-9, "scale: 2 * -30 = -60")

joints, _, clamped = map_pose(m, dict(leader, shoulder_lift=-10.0, wrist_roll=200.0))
expect(joints[1] == 0 and joints[5] == 120 and clamped == ["J2", "J6"],
       "clamped to the PiPER's limits (J2 >= 0, J6 <= 120) and reported")

m["gripper"]["invert"] = True
_, mm, _ = map_pose(m, dict(leader, gripper=0.0))
expect(abs(mm - 70.0) < 1e-9, "inverted gripper: 0% -> 70 mm")
_, mm, _ = map_pose(m, dict(leader, gripper=150.0))
expect(abs(mm - 0.0) < 1e-9, "gripper past 100% is held to the range")

step = step_towards([0.0, 10.0, -5.0], [1.0, 9.9, 5.0], 0.3)
expect(close(step, [0.3, 9.9, -4.7]), "each joint moves at most max_step per cycle, either way")

print(f"\n{'ALL PASSED' if failures == 0 else 'SOME FAILED'} ({failures} failures)")
sys.exit(1 if failures else 0)
