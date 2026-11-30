#!/usr/bin/env python3
"""Teleoperate an AgileX PiPER from an SO-101 leader arm, both through Cereb (wireless or wired).

    SO-101 leader -- Cereb node (TTL) ~~ Hub ~~ Cereb node (CAN) -- PiPER
                         |                          |
             /tmp/cereb/leader-XXXX       /tmp/cereb/can-XXXX -> slcand -> can_left
                         \\---- this program: read the leader, command the PiPER ----/

The leader is read with lerobot's SO-101 leader code (its calibration, in degrees); the PiPER is
commanded with piper_sdk at 200 Hz: MotionCtrl_2 (CAN control, joint
mode), JointCtrl, GripperCtrl. Needs lerobot (for a real leader), piper_sdk and python-can.

Modes, safest first:
  (default)  dry run: reads the leader (and the PiPER, read-only, with --piper) and prints what
             it would command. Never enables the arm or sends a motion command.
  --align    with both arms held in the same pose, sets each joint's offset in the mapping file
             from the PiPER's measured joints. Read-only.
  --live     commands the PiPER. Refuses unless the mapping file says "confirmed": true (set it
             by hand after checking every joint's direction in the dry run), and the arm isn't in
             leader (teaching) mode. Starts by ramping from where the PiPER is to the leader's
             pose at --start-speed; then follows at most --max-speed deg/s per joint.

    # dry run with the leader alone, then with the PiPER's joints alongside (read-only):
    python -m cereb.tools.so101_piper_teleop --leader /tmp/cereb/leader-65E0 --leader-id leader_arm_1
    python -m cereb.tools.so101_piper_teleop --leader /tmp/cereb/leader-65E0 --piper can_left
    # both arms in the same pose: set the offsets
    python -m cereb.tools.so101_piper_teleop --leader /tmp/cereb/leader-65E0 --piper can_left --align
    # edit the mapping file: check signs, then "confirmed": true; then
    python -m cereb.tools.so101_piper_teleop --leader /tmp/cereb/leader-65E0 --piper can_left --live

--leader fake moves a pretend leader slowly (no lerobot needed), for trying the program against
cereb.tools.fake_piper; --leader fake-stall also stops answering for 2 s, 6 s in.

Stopping: Ctrl-C (or a leader that stops answering) stops sending commands. A PiPER with no
commands holds its position, motors enabled (docs/roadmap.md, "Stopping safely"); this program
never disables the arm, which would drop a raised arm.
"""

import argparse
import json
import math
import os
import signal
import sys
import threading
import time

CYCLE_S = 0.005  # 200 Hz
LEADER_JOINTS = ["shoulder_pan", "shoulder_lift", "elbow_flex", "wrist_flex", "wrist_roll"]
PIPER_JOINTS = ["J1", "J2", "J3", "J4", "J5", "J6"]
DEFAULT_MAPPING_PATH = os.path.expanduser("~/.config/cereb/so101_piper.json")
FAKE_FIRMWARE = "S-VFAKE1"  # cereb.tools.fake_piper: allowed without a confirmed mapping

# PiPER piper = sign * scale * leader + offset, then clamped to [min, max] (degrees). The limits
# are the arm's stored ones (docs/roadmap.md, "First arm: AgileX PiPER"), J6 clamped to +-120.
# J4 (forearm roll) has no SO-101 joint: held at 0, which leaves PiPER with the SO-101's layout. Signs and offsets are placeholders until --align and a dry run.
DEFAULT_MAPPING = {
    "confirmed": False,
    "joints": {
        "J1": {"leader": "shoulder_pan", "sign": 1, "scale": 1.0, "offset": 0.0, "min": -150, "max": 150},
        "J2": {"leader": "shoulder_lift", "sign": 1, "scale": 1.0, "offset": 0.0, "min": 0, "max": 180},
        "J3": {"leader": "elbow_flex", "sign": 1, "scale": 1.0, "offset": 0.0, "min": -170, "max": 0},
        "J4": {"fixed": 0.0, "min": -100, "max": 100},
        "J5": {"leader": "wrist_flex", "sign": 1, "scale": 1.0, "offset": 0.0, "min": -70, "max": 70},
        "J6": {"leader": "wrist_roll", "sign": 1, "scale": 1.0, "offset": 0.0, "min": -120, "max": 120},
    },
    # SO-101 gripper 0-100 (lerobot's range, 0 = its calibrated minimum) -> PiPER mm 0-70.
    "gripper": {"leader": "gripper", "invert": False, "min_mm": 0.0, "max_mm": 70.0, "effort": 1000},
}


def load_mapping(path):
    if not os.path.exists(path):
        save_mapping(path, DEFAULT_MAPPING)
        print(f"[teleop] new mapping file {path}: placeholder signs and offsets, not confirmed")
    with open(path) as f:
        return json.load(f)


def save_mapping(path, mapping):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        json.dump(mapping, f, indent=2)
        f.write("\n")


def map_pose(mapping, leader):
    """Leader {name: deg (gripper 0-100)} -> (PiPER joints in deg, gripper mm, clamped joint names)."""
    joints, clamped = [], []
    for name in PIPER_JOINTS:
        m = mapping["joints"][name]
        v = m["fixed"] if "fixed" in m else m["sign"] * m["scale"] * leader[m["leader"]] + m["offset"]
        c = min(max(v, m["min"]), m["max"])
        if c != v:
            clamped.append(name)
        joints.append(c)
    g = mapping["gripper"]
    frac = min(max(leader[g["leader"]] / 100.0, 0.0), 1.0)
    if g["invert"]:
        frac = 1.0 - frac
    mm = g["min_mm"] + frac * (g["max_mm"] - g["min_mm"])
    return joints, mm, clamped


def step_towards(current, target, max_step):
    return [c + max(-max_step, min(max_step, t - c)) for c, t in zip(current, target)]


# --- the leader ------------------------------------------------------------------------------

class Leader:
    """The SO-101 leader through lerobot, read on its own thread so a slow read never delays
    the 200 Hz command cycle. latest() is the newest pose and its age."""

    def __init__(self, port, leader_id, hz=100.0):
        self._pose, self._t = None, 0.0
        # Paced: through cereb-wireless-bridge a repeated read is answered from the node's newest
        # published reply at once, and an unpaced loop spun at ~6,000 reads/s, holding Python's
        # lock against the 200 Hz command cycle.
        self._period = 1.0 / hz
        self.reads = self.failures = 0
        self._stop = threading.Event()
        if port in ("fake", "fake-stall"):
            self._stall = port == "fake-stall"
            self._read = self._fake_read
            self._t0 = time.monotonic()
        else:
            from lerobot.teleoperators.so_leader import SOLeader, SOLeaderTeleopConfig
            self.arm = SOLeader(SOLeaderTeleopConfig(port=port, id=leader_id, use_degrees=True))
            self.arm.connect(calibrate=False)
            if not self.arm.is_calibrated:
                raise SystemExit(f"[teleop] the leader's calibration ({leader_id}) doesn't match the arm: "
                                 "run lerobot-calibrate for it first")
            self._read = self._lerobot_read
        self._thread = threading.Thread(target=self._loop, daemon=True)
        self._thread.start()

    def _lerobot_read(self):
        a = self.arm.get_action()
        return {k.removesuffix(".pos"): v for k, v in a.items()}

    def _fake_read(self):
        """A slow, bounded wave: every joint +-15 deg around 0, gripper 0-60."""
        t = time.monotonic() - self._t0
        if self._stall and 6 <= t < 8:  # fake-stall: no answer for 2 s, 6 s in
            time.sleep(2)
            raise TimeoutError("fake-stall: no reply")
        time.sleep(0.003)  # about a wireless sync read
        pose = {name: 15 * math.sin(2 * math.pi * 0.1 * t + i) for i, name in enumerate(LEADER_JOINTS)}
        pose["gripper"] = 30 * (1 - math.cos(2 * math.pi * 0.1 * t))
        return pose

    def _loop(self):
        t_next = time.monotonic()
        while not self._stop.is_set():
            t_next = max(t_next + self._period, time.monotonic())
            time.sleep(max(0.0, t_next - self._period - time.monotonic()))
            try:
                pose = self._read()
            except Exception as e:  # a failed read: count it; latest() ages meanwhile
                self.failures += 1
                if self.failures % 50 == 1:
                    print(f"[teleop] leader read failed: {e}", flush=True)
                time.sleep(0.01)
                continue
            self._pose, self._t = pose, time.monotonic()
            self.reads += 1

    def latest(self):
        return self._pose, (time.monotonic() - self._t) if self._pose else math.inf

    def close(self):
        self._stop.set()
        self._thread.join(timeout=1)
        if hasattr(self, "arm"):
            self.arm.disconnect()


# --- the PiPER -------------------------------------------------------------------------------

class Piper:
    def __init__(self, channel):
        from piper_sdk import C_PiperInterface_V2
        self.sdk = C_PiperInterface_V2(can_name=channel, judge_flag=True)
        self.sdk.ConnectPort()
        firmware = None
        for _ in range(3):  # piper_sdk can miss a quick reply to its query on connect
            end = time.monotonic() + 1.5
            while time.monotonic() < end and not isinstance(self.sdk.GetPiperFirmwareVersion(), str):
                time.sleep(0.05)
            firmware = self.sdk.GetPiperFirmwareVersion()
            if isinstance(firmware, str):
                break
            self.sdk.SearchPiperFirmwareVersion()
        self.firmware = firmware if isinstance(firmware, str) else None
        time.sleep(1.0)  # let piper_sdk's rate counters settle

    def joint_hz(self):
        return self.sdk.GetArmJointMsgs().Hz

    def joints(self):
        js = self.sdk.GetArmJointMsgs().joint_state
        return [js.joint_1 / 1000, js.joint_2 / 1000, js.joint_3 / 1000, js.joint_4 / 1000,
                js.joint_5 / 1000, js.joint_6 / 1000]

    def gripper_mm(self):
        return self.sdk.GetArmGripperMsgs().gripper_state.grippers_angle / 1000

    def enable(self, timeout=5.0):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            if self.sdk.EnablePiper():
                return True
            time.sleep(0.05)
        return False

    def command(self, joints, gripper_mm, speed_pct, effort):
        self.sdk.MotionCtrl_2(0x01, 0x01, speed_pct, 0x00)
        self.sdk.JointCtrl(*[int(round(j * 1000)) for j in joints])
        self.sdk.GripperCtrl(int(round(gripper_mm * 1000)), effort, 0x01, 0)

    def close(self):
        self.sdk.DisconnectPort()


# --- modes -----------------------------------------------------------------------------------

def fmt(values, width=7):
    return " ".join(f"{v:{width}.1f}" for v in values)


def run_dry(args, mapping, leader, piper):
    print("[teleop] DRY RUN: nothing is sent to the arm. Ctrl-C to stop.")
    print(f"{'':10}{'J1':>7} {'J2':>7} {'J3':>7} {'J4':>7} {'J5':>7} {'J6':>7}  grip mm")
    print(f"{'leader':10}{'pan':>7} {'lift':>7} {'elbow':>7} {'':>7} {'wflex':>7} {'wroll':>7}  grip %")
    reads, t_reads = leader.reads, time.monotonic()
    try:
        while True:
            time.sleep(0.2)
            pose, age = leader.latest()
            if pose is None:
                print("[teleop] waiting for the leader...")
                continue
            now = time.monotonic()
            rate, reads, t_reads = (leader.reads - reads) / (now - t_reads), leader.reads, now
            print(f"{'leader':10}{fmt([pose[n] for n in LEADER_JOINTS[:3]])} {'':>7} "
                  f"{fmt([pose[n] for n in LEADER_JOINTS[3:]])} {pose['gripper']:7.1f}   "
                  f"({rate:.0f} reads/s, {leader.failures} failed)")
            joints, mm, clamped = map_pose(mapping, pose)
            line = f"would send{fmt(joints)} {mm:7.1f}"
            if clamped:
                line += f"  clamped {','.join(clamped)}"
            if age > args.leader_timeout:
                line += f"  LEADER STALE ({age * 1000:.0f} ms): would stop sending"
            print(line)
            if piper:
                print(f"PiPER now {fmt(piper.joints())} {piper.gripper_mm():7.1f}   "
                      f"(feedback {piper.joint_hz():.0f} Hz)")
    except KeyboardInterrupt:
        pass


def run_align(args, mapping, leader, piper):
    """Offsets so the leader's current pose maps to the PiPER's current pose."""
    poses, measured = [], []
    end = time.monotonic() + 1.0
    while time.monotonic() < end:
        pose, age = leader.latest()
        if pose is not None and age < args.leader_timeout:
            poses.append(pose)
            measured.append(piper.joints())
        time.sleep(0.02)
    if not poses:
        raise SystemExit("[teleop] align: no leader reads")
    avg = {k: sum(p[k] for p in poses) / len(poses) for k in poses[0]}
    pj = [sum(m[i] for m in measured) / len(measured) for i in range(6)]
    for i, name in enumerate(PIPER_JOINTS):
        m = mapping["joints"][name]
        if "fixed" in m:
            continue
        m["offset"] = round(pj[i] - m["sign"] * m["scale"] * avg[m["leader"]], 2)
        print(f"[teleop] {name}: PiPER {pj[i]:7.1f}, leader {m['leader']} {avg[m['leader']]:7.1f} "
              f"-> offset {m['offset']:7.1f}")
    mapping["confirmed"] = False  # new offsets: check them in a dry run first
    save_mapping(args.mapping, mapping)
    print(f"[teleop] saved {args.mapping} (not confirmed). Dry-run, move each joint, check the "
          "directions (sign), then set \"confirmed\": true.")


def run_live(args, mapping, leader, piper):
    fake = piper.firmware == FAKE_FIRMWARE
    if not mapping.get("confirmed") and not fake:
        raise SystemExit(f"[teleop] {args.mapping} isn't confirmed: dry-run, check every joint, then "
                         "set \"confirmed\": true")
    if piper.joint_hz() < 100:
        raise SystemExit(f"[teleop] PiPER joint feedback at {piper.joint_hz():.0f} Hz: a PiPER in leader "
                         "(teaching) mode, or nothing on the bus. Not commanding it.")
    pose, age = leader.latest()
    if pose is None or age > args.leader_timeout:
        raise SystemExit("[teleop] no fresh leader pose: not starting")
    if not piper.enable():
        raise SystemExit("[teleop] the PiPER's motors didn't report enabled")
    current = piper.joints()
    grip = piper.gripper_mm()
    print(f"[teleop] LIVE{' (fake PiPER)' if fake else ''}: ramping to the leader at {args.start_speed} "
          f"deg/s, then following at up to {args.max_speed} deg/s. Ctrl-C stops sending (the arm holds).")
    speed, ramping = args.start_speed, True
    t_next, last_print, stale = time.perf_counter(), 0.0, False
    try:
        while True:
            pose, age = leader.latest()
            if age > args.leader_timeout:
                if not stale:
                    print(f"[teleop] leader silent for {age * 1000:.0f} ms: stopped sending (the arm holds)")
                stale = True
                if age > args.leader_giveup:
                    print("[teleop] leader lost: exiting")
                    return
                time.sleep(0.02)
                t_next = time.perf_counter()
                continue
            if stale:
                # Back: ramp again from wherever the arm is.
                print("[teleop] leader back: ramping again")
                current, grip, speed, ramping, stale = piper.joints(), piper.gripper_mm(), args.start_speed, True, False
            target, mm, _ = map_pose(mapping, pose)
            current = step_towards(current, target, speed * CYCLE_S)
            grip += max(-args.gripper_speed * CYCLE_S, min(args.gripper_speed * CYCLE_S, mm - grip))
            piper.command(current, grip, args.speed_pct, mapping["gripper"]["effort"])
            if ramping and max(abs(t - c) for t, c in zip(target, current)) < 0.5:
                print("[teleop] reached the leader's pose: following")
                speed, ramping = args.max_speed, False
            now = time.monotonic()
            if now - last_print > 1.0:
                last_print = now
                print(f"sent {fmt(current)} {grip:7.1f}   PiPER {fmt(piper.joints())}", flush=True)
            # A missed cycle is skipped, not made up (a burst would crowd the arm's feedback).
            t_next = max(t_next + CYCLE_S, time.perf_counter())
            time.sleep(max(0.0, t_next - time.perf_counter()))
    except KeyboardInterrupt:
        print("\n[teleop] stopped sending: the arm holds its position, enabled")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--leader", required=True, help="the SO-101 leader's port (a bridge PTY), or 'fake'")
    ap.add_argument("--leader-id", default="leader_arm_1", help="its lerobot calibration id")
    ap.add_argument("--leader-hz", type=float, default=100, help="leader reads per second (default 100)")
    ap.add_argument("--piper", help="the PiPER's SocketCAN interface (e.g. can_left); optional in a dry run")
    ap.add_argument("--mapping", default=DEFAULT_MAPPING_PATH, help="mapping file (default %(default)s)")
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument("--align", action="store_true", help="set the offsets from both arms' current pose")
    mode.add_argument("--live", action="store_true", help="command the PiPER")
    ap.add_argument("--start-speed", type=float, default=10, help="deg/s while ramping to the leader (default 10)")
    ap.add_argument("--max-speed", type=float, default=60, help="deg/s per joint while following (default 60)")
    ap.add_argument("--gripper-speed", type=float, default=50, help="mm/s (default 50)")
    ap.add_argument("--speed-pct", type=int, default=50, help="MotionCtrl_2's speed percent (default 50)")
    ap.add_argument("--leader-timeout", type=float, default=0.1,
                    help="s without a leader read before commands stop (default 0.1)")
    ap.add_argument("--leader-giveup", type=float, default=5.0,
                    help="s without a leader read before exiting (default 5)")
    args = ap.parse_args()
    if (args.align or args.live) and not args.piper:
        ap.error("--align and --live need --piper")

    # `kill` stops it the way Ctrl-C does: stop sending, close the ports.
    signal.signal(signal.SIGTERM, lambda *_: (_ for _ in ()).throw(KeyboardInterrupt()))
    mapping = load_mapping(args.mapping)
    leader = Leader(args.leader, args.leader_id, args.leader_hz)
    piper = None
    try:
        if args.piper:
            piper = Piper(args.piper)
            print(f"[teleop] PiPER on {args.piper}: firmware {piper.firmware}, joint feedback "
                  f"{piper.joint_hz():.0f} Hz")
        if args.align:
            run_align(args, mapping, leader, piper)
        elif args.live:
            run_live(args, mapping, leader, piper)
        else:
            run_dry(args, mapping, leader, piper)
    finally:
        leader.close()
        if piper:
            piper.close()


if __name__ == "__main__":
    sys.exit(main())
