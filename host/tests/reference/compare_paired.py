#!/usr/bin/env python3
"""Checks Cereb's paired-mode arm code against lerobot, natively (no hardware):

1. firmware/src/paired/arm_calibration.cpp vs lerobot's own FeetechMotorsBus._normalize() /
   _unnormalize(), for every raw value 0..4095 of every joint, using real lerobot calibration
   files, and the full leader raw -> normalized -> int16 wire -> follower goal chain against
   lerobot-teleoperate's float path (leader._normalize -> follower._unnormalize).
2. firmware/src/motor/feetech_packet.cpp's SYNC_READ / SYNC_WRITE packets vs scservo_sdk's
   GroupSyncRead / GroupSyncWrite, byte for byte (captured through a PTY).

Run with lerobot's Python (tools/check.sh uses $LEROBOT_PY):
    /path/to/lerobot/.venv/bin/python compare_paired.py [--leader ID] [--follower ID]
"""
import argparse
import json
import os
import pty
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, "..", "..", "..")
FW = os.path.join(ROOT, "firmware", "src")
NATIVE = os.path.join(ROOT, "firmware", "test", "native")  # the C++ drivers built below
BIN = os.path.join(ROOT, "firmware", ".pio", "test-bin")  # build output, not in git
os.makedirs(BIN, exist_ok=True)
CAL = os.path.expanduser("~/.cache/huggingface/lerobot/calibration")  # lerobot's own store
FIXTURES = os.path.join(HERE, "fixtures")  # a real SO-101 leader/follower pair, calibrated by lerobot
NAMES = ["shoulder_pan", "shoulder_lift", "elbow_flex", "wrist_flex", "wrist_roll", "gripper"]


def build(name, sources, includes):
    exe = os.path.join(BIN, name)
    cmd = ["g++", "-std=c++17", "-O2", "-Wall"] + sum((["-I", i] for i in includes), []) + sources + ["-o", exe]
    subprocess.run(cmd, check=True)
    return exe


def lerobot_bus(cal_path):
    from lerobot.motors import Motor, MotorCalibration, MotorNormMode
    from lerobot.motors.feetech import FeetechMotorsBus
    cal = {k: MotorCalibration(**v) for k, v in json.load(open(cal_path)).items()}
    motors = {n: Motor(i + 1, "sts3215", MotorNormMode.RANGE_0_100 if n == "gripper" else MotorNormMode.RANGE_M100_100)
              for i, n in enumerate(NAMES)}
    return FeetechMotorsBus(port="/dev/null", motors=motors, calibration=cal), cal


def check_normalization(leader_path, follower_path):
    exe = build("norm_driver", [os.path.join(NATIVE, "norm_driver.cpp"), os.path.join(FW, "paired", "arm_calibration.cpp")],
                [os.path.join(FW, "paired")])
    ok = True
    lbus, lcal = lerobot_bus(leader_path)
    fbus, fcal = lerobot_bus(follower_path)
    # 1a. normalize/unnormalize per joint, leader calibration
    stdin = "".join(f"{lcal[n].range_min} {lcal[n].range_max} {int(n == 'gripper')}\n" for n in NAMES)
    out = subprocess.run([exe], input=stdin, capture_output=True, text=True, check=True).stdout.split("END\n")
    for i, n in enumerate(NAMES):
        rows = [r.split() for r in out[i].strip().splitlines()]
        ref_norm = lbus._normalize({i + 1: int(r[0]) for r in rows[:1]})  # warm-up / API check
        worst_norm = worst_unnorm = 0.0
        for r in rows:
            raw, fw_norm, fw_un = int(r[0]), float(r[1]), int(r[3])
            ref = lbus._normalize({i + 1: raw})[i + 1]
            worst_norm = max(worst_norm, abs(ref - fw_norm))
            ref_un = lbus._unnormalize({i + 1: ref})[i + 1]
            worst_unnorm = max(worst_unnorm, abs(ref_un - fw_un))
        print(f"  {n:13s} [{lcal[n].range_min},{lcal[n].range_max}]: max |normalize diff| {worst_norm:.5f}, "
              f"max |unnormalize diff| {worst_unnorm} ticks")
        ok &= worst_norm < 1e-3 and worst_unnorm <= 1
    # 1b. leader -> wire -> follower chain vs lerobot's float chain
    stdin = "".join(f"{lcal[n].range_min} {lcal[n].range_max} {int(n == 'gripper')} "
                    f"{fcal[n].range_min} {fcal[n].range_max} {int(n == 'gripper')}\n" for n in NAMES)
    out = subprocess.run([exe, "chain"], input=stdin, capture_output=True, text=True, check=True).stdout.split("END\n")
    for i, n in enumerate(NAMES):
        worst = 0
        for r in out[i].strip().splitlines():
            raw, fw_goal = map(int, r.split())
            ref_goal = fbus._unnormalize({i + 1: lbus._normalize({i + 1: raw})[i + 1]})[i + 1]
            worst = max(worst, abs(ref_goal - fw_goal))
        print(f"  chain {n:13s}: max |follower goal diff vs lerobot| {worst} ticks")
        ok &= worst <= 1
    return ok


def check_packets():
    exe = build("pkt_driver", [os.path.join(NATIVE, "pkt_driver.cpp"), os.path.join(FW, "motor", "feetech_packet.cpp")],
                [os.path.join(FW, "motor")])
    fw = [bytes.fromhex(l) for l in subprocess.run([exe], capture_output=True, text=True, check=True).stdout.split()]
    import scservo_sdk as scs
    master, slave = pty.openpty()
    port = scs.PortHandler(os.ttyname(slave))
    # A PTY has no wire, so its baud rate changes no byte. A standard rate, because macOS can't
    # set a custom one such as 1,000,000 on a PTY ("Inappropriate ioctl for device").
    port.baudrate = 115200
    port.openPort()
    ph = scs.PacketHandler(0)
    sdk = []
    for addr, ln in [(56, 2), (56, 6), (9, 4)]:
        g = scs.GroupSyncRead(port, ph, addr, ln)
        for i in range(1, 7): g.addParam(i)
        g.txPacket(); sdk.append(os.read(master, 4096))
        port.is_using = False  # txPacket() leaves the port "busy" until a reply is read; there is none here
    for addr, ln, vals in [(42, 2, [2048, 1000, 3000, 2047, 100, 4000]), (40, 1, [0] * 6), (40, 1, [1] * 6)]:
        g = scs.GroupSyncWrite(port, ph, addr, ln)
        for i, v in zip(range(1, 7), vals): g.addParam(i, list(v.to_bytes(ln, "little")))
        g.txPacket(); sdk.append(os.read(master, 4096))
    names = ["sync_read Present_Position", "sync_read Pos+Speed+Load", "sync_read Min/Max limits",
             "sync_write Goal_Position", "sync_write torque off", "sync_write torque on"]
    ok = len(fw) == len(sdk)
    for n, a, b in zip(names, fw, sdk):
        print(f"  {'OK  ' if a == b else 'DIFF'} {n}" + ("" if a == b else f"\n    fw  {a.hex(' ')}\n    sdk {b.hex(' ')}"))
        ok &= a == b
    return ok


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--leader", help="a calibration ID in lerobot's store (teleoperators/so_leader/), "
                   "or a .json path; default: fixtures/so101_leader.json")
    p.add_argument("--follower", help="likewise for robots/so_follower/; default: fixtures/so101_follower.json")
    a = p.parse_args()

    def cal_path(arg, kind, fixture):
        if not arg:
            return os.path.join(FIXTURES, fixture)
        return arg if arg.endswith(".json") else os.path.join(CAL, kind, f"{arg}.json")

    print("normalization (lerobot _normalize/_unnormalize):")
    ok = check_normalization(cal_path(a.leader, "teleoperators/so_leader", "so101_leader.json"),
                             cal_path(a.follower, "robots/so_follower", "so101_follower.json"))
    print("packets (scservo_sdk):")
    ok &= check_packets()
    print("PASS" if ok else "FAIL")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
