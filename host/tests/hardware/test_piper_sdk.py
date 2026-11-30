#!/usr/bin/env python3
"""piper_sdk through a Cereb in wired CAN mode, against the fake PiPER (cereb.tools.fake_piper)
on a second Cereb: the traffic of tomorrow's arm with no arm (docs/roadmap.md, CAN Phase 1).

Board A runs piper_sdk (python-can's slcan interface, so no slcand or sudo). Board B runs the
fake arm. Checks:
  - piper_sdk connects and reads the firmware string and the motor limits it queries on connect;
  - feedback arrives at the arm's rates (joints ~200 Hz, CAN ~3,000 frames/s);
  - piper_sdk's 200 Hz command cycle (MotionCtrl_2, JointCtrl, GripperCtrl) for --seconds: the
    fake arm's joints and gripper follow the commands, read back through piper_sdk;
  - afterwards, both boards' drop counters (`?`) unchanged.

Safety: it only sends motion commands to an arm reporting fake_piper's firmware string
("S-VFAKE1"); a real PiPER reports its own and the test stops before commanding anything.

    pip install piper_sdk python-can pyserial
    PYTHONPATH=host python3 host/tests/hardware/test_piper_sdk.py PORT_A PORT_B

Use --channel can0 --interface socketcan for board A to go through slcand instead (the fake
arm still opens board B over slcan). For wireless CAN (docs/wireless-can.md), A is the bridge's
PTY under slcand, and B may be under slcand too: --fake-interface socketcan, PORT_B its
interface name (B's counters are then not read; the fake's own counts still are):
    test_piper_sdk.py /tmp/cereb/can-BBA8 can0 --channel can_w --interface socketcan --fake-interface socketcan
"""

import argparse
import ast
import math
import os
import signal
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(__file__))
from slcan_board import SlcanBoard  # noqa: E402

from cereb.tools.fake_piper import FAKE_FIRMWARE  # noqa: E402

from piper_sdk import C_PiperInterface_V2  # noqa: E402

failures = 0
COUNTERS = ("tx_rejected", "tx_failed", "rx_missed", "rx_overrun", "usb_dropped", "bus_off_count")


def check(name, ok, detail=""):
    global failures
    failures += 0 if ok else 1
    print(f"{'PASS' if ok else 'FAIL'}  {name}" + (f"  ({detail})" if detail else ""))


def wait_for(cond, timeout):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if cond():
            return True
        time.sleep(0.05)
    return cond()


def counters(port):
    b = SlcanBoard(port)
    try:
        return b.counters()
    finally:
        b.close(close_channel=False)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("port_a", help="board A (piper_sdk side): serial port")
    ap.add_argument("port_b", help="board B (fake arm side): serial port")
    ap.add_argument("--channel", help="piper_sdk's channel instead of PORT_A (e.g. can0)")
    ap.add_argument("--interface", default="slcan", help="piper_sdk's python-can interface (default slcan)")
    ap.add_argument("--fake-interface", default="slcan",
                    help="the fake arm's python-can interface on PORT_B (default slcan; socketcan: "
                         "PORT_B is an interface name, and B's counters aren't read)")
    ap.add_argument("--seconds", type=float, default=20, help="command cycle length")
    args = ap.parse_args()
    over_slcan = args.interface == "slcan"

    before = {p: counters(p) for p in ([args.port_a] if over_slcan else []) +
              ([args.port_b] if args.fake_interface == "slcan" else [])}

    # A's channel opens first: until a node on the bus acknowledges B's frames, B retransmits
    # one and refuses the rest, as any CAN node alone on a bus would.
    piper = C_PiperInterface_V2(can_name=args.channel or args.port_a, can_auto_init=False)
    piper.CreateCanBus(args.channel or args.port_a, bustype=args.interface, judge_flag=False)

    # The fake arm in its own process, as a real arm is: in this one, piper_sdk's reader threads
    # would hold Python's GIL and stall it.
    host_dir = os.path.join(os.path.dirname(__file__), "..", "..")
    env = dict(os.environ, PYTHONPATH=os.pathsep.join(filter(None, [host_dir, os.environ.get("PYTHONPATH")])))
    arm = subprocess.Popen([sys.executable, "-m", "cereb.tools.fake_piper", args.port_b,
                            "--interface", args.fake_interface],
                           env=env, stdout=subprocess.PIPE, text=True)
    time.sleep(1.0)
    piper.ConnectPort()
    try:
        # ConnectPort() queries the firmware, but piper_sdk clears its buffer after sending the
        # query, so a reply quicker than that (Cereb's ~1.6 ms against Python's 5 ms thread
        # switches) is lost. Query again, as a caller would.
        firmware, tries = None, 0
        while firmware is None and tries < 3:
            if tries:
                piper.SearchPiperFirmwareVersion()
            tries += 1
            if wait_for(lambda: isinstance(piper.GetPiperFirmwareVersion(), str), 1.5):
                firmware = piper.GetPiperFirmwareVersion()
        check("firmware version read", firmware is not None,
              f"{firmware}, {'on connect' if tries == 1 else f'query {tries} (the one on connect was lost)'}")
        if firmware != FAKE_FIRMWARE:
            print(f"STOP: the arm reports {firmware!r}, not the fake's {FAKE_FIRMWARE!r}: "
                  "no motion commands sent to what may be a real arm")
            return 1
        # piper_sdk 0.6.2 builds its six-motor container from one shared default object
        # (m1..m6 = the same ArmMsgFeedbackCurrentMotorAngleLimitMaxSpd), so every motor shows the
        # last 0x473 reply: motor 6's. Check that one reply arrived whole.
        m6 = piper.GetAllMotorAngleLimitMaxSpd().all_motor_angle_limit_max_spd.motor[6]
        got = (m6.motor_num, m6.max_angle_limit, m6.min_angle_limit, m6.max_joint_spd)
        check("motor limits read (0x472 -> 0x473, motor 6)", got == (6, 1800, -1800, 3000), str(got))

        time.sleep(2)  # let piper_sdk's rate counters settle
        joint_hz = piper.GetArmJointMsgs().Hz
        fps = piper.GetCanFps()
        check("joint feedback ~200 Hz", 180 <= joint_hz <= 220, f"{joint_hz:.0f} Hz")
        check("CAN feedback ~3,000 frames/s", 2700 <= fps <= 3300, f"{fps:.0f} frames/s")

        # piper_sdk's 200 Hz cycle, as a teleop sends it: J1 and J6 swing +-10 deg,
        # the gripper 0-50 mm, slowly enough for the fake arm's speed limit.
        worst, t0, n = 0.0, time.perf_counter(), 0
        t_next = t0
        while time.perf_counter() - t0 < args.seconds:
            t = time.perf_counter() - t0
            j = int(10_000 * math.sin(2 * math.pi * 0.25 * t))
            g = int(25_000 * (1 - math.cos(2 * math.pi * 0.25 * t)))
            piper.MotionCtrl_2(0x01, 0x01, 50, 0x00)
            piper.JointCtrl(j, 0, 0, 0, 0, -j)
            piper.GripperCtrl(g, 1000, 0x01, 0)
            n += 1
            if t > 1:  # after the start-up transient: how far feedback lags the command
                fb = piper.GetArmJointMsgs().joint_state
                worst = max(worst, abs(fb.joint_1 - j) / 1000)
            # A missed cycle is skipped, not made up: catching up would burst commands that
            # outrank the arm's feedback on the bus.
            t_next = max(t_next + 0.005, time.perf_counter())
            time.sleep(max(0, t_next - time.perf_counter()))
        rate = n / args.seconds
        check("command cycle ran at ~200 Hz", 190 <= rate <= 205, f"{rate:.0f} Hz, {n * 5} frames")
        check("joint feedback follows the commands", worst < 3.0, f"J1 at most {worst:.2f} deg behind")
        time.sleep(1.5)
        fb = piper.GetArmJointMsgs().joint_state
        gr = piper.GetArmGripperMsgs().gripper_state
        check("feedback settles on the last command",
              abs(fb.joint_1 - j) <= 1 and abs(fb.joint_6 + j) <= 1 and abs(gr.grippers_angle - g) <= 1,
              f"J1 {fb.joint_1} vs {j}, J6 {fb.joint_6} vs {-j}, gripper {gr.grippers_angle} vs {g}")
        check("status reports CAN control", piper.GetArmStatus().arm_status.ctrl_mode == 0x01)
    finally:
        arm.send_signal(signal.SIGINT)  # the arm first, for the same reason
        out = arm.communicate(timeout=5)[0]
        piper.DisconnectPort()
    # The fake's last line: "fake PiPER: {counts} refused by the bus: N"
    last = [line for line in out.splitlines() if line.startswith("fake PiPER:")]
    counts, refused = ({}, None)
    if last:
        head, _, tail = last[-1].partition(" refused by the bus: ")
        counts, refused = ast.literal_eval(head.split(":", 1)[1].strip()), int(tail)
    expected = n * 5  # 0x151, 0x155-0x157, 0x159
    check("fake arm received every command frame", counts.get("commands", 0) >= expected,
          f"{counts.get('commands')} of {expected}")
    check("fake arm's frames all accepted", refused == 0, f"{counts}, refused {refused}")

    time.sleep(0.5)
    for p, c0 in before.items():
        c = counters(p)
        moved = {k: c[k] - c0[k] for k in COUNTERS if c[k] != c0[k]}
        check(f"drop counters unchanged on {p[-30:]}", not moved, str(moved or {k: c[k] for k in ("tx_frames", "rx_frames")}))

    print("\nALL PASSED (0 failures)" if failures == 0 else f"\nSOME FAILED ({failures} failures)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
