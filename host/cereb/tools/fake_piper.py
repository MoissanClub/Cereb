#!/usr/bin/env python3
"""A fake AgileX PiPER arm on a CAN bus, for testing Cereb's wired CAN (slcan) with piper_sdk
and no arm (docs/roadmap.md, CAN Phase 1).

Put it on the far end of the bus -- for example a second Cereb in wired CAN mode, opened here
over slcan -- and run the real piper_sdk against the near end. It sends
the arm's feedback at about the real rates and answers the queries piper_sdk sends on connect:

- every 5 ms (200 Hz): status 0x2A1, end pose 0x2A2-0x2A4, joints 0x2A5-0x2A7, gripper 0x2A8 and
  the motors' high-speed states 0x251-0x256; every 25 ms the low-speed states 0x261-0x266.
  About 3,040 frames/s, as AgileX quotes for the real arm;
- firmware query 0x4AF -> the version string in 0x4AF frames ("S-VFAKE1": the real arm's
  "S-V1.7-3" would let a test mistake a real arm for this one);
- motor limit queries 0x472 -> 0x473 (angle limits, max speed) or 0x47C (max acceleration);
- MotionCtrl_2 0x151 sets the control mode it reports; JointCtrl 0x155-0x157 and GripperCtrl
  0x159 set the targets, which the joints and gripper follow at a limited speed (so a reader sees
  them move); enable/disable 0x471 sets each motor's enabled flag.

Only for protocol, load and latency tests: no kinematics (end pose stays 0), no physics.

A serial port is spoken to in slcan directly, each 5 ms cycle's frames in one write: python-can's
slcan interface reads a byte per system call and waits for every frame to go out, which can't
keep up with 3,000 frames/s. A SocketCAN name goes through python-can.

    pip install pyserial            # plus python-can for --interface socketcan
    PYTHONPATH=host python3 -m cereb.tools.fake_piper /dev/ttyACM1
    PYTHONPATH=host python3 -m cereb.tools.fake_piper can1 --interface socketcan
"""

import argparse
import queue
import struct
import threading
import time

# Reported by default instead of a real version, so test_piper_sdk.py can tell it from a real arm
# and never send motion commands to one. 8 characters from "S-V", as piper_sdk reads it.
FAKE_FIRMWARE = "S-VFAKE1"
FEEDBACK_PERIOD = 0.005  # 200 Hz, as the real arm
LOW_SPEED_EVERY = 5  # low-speed driver states every 5th cycle (40 Hz)
JOINT_SPEED = 60_000  # how fast a joint follows its target, in 0.001 deg/s
GRIPPER_SPEED = 50_000  # in 0.001 mm/s

# Per joint: max and min angle limit (0.1 deg) and max speed (0.001 rad/s), as 0x473 reports
# them; the angles are PiPER's stored joint limits (roadmap, "First arm: AgileX PiPER").
JOINT_LIMITS = [(1500, -1500, 3000), (1800, 0, 3000), (0, -1700, 3000),
                (1000, -1000, 3000), (700, -700, 3000), (1800, -1800, 3000)]
MAX_ACC = 500  # 0.01 rad/s^2, as 0x47C reports it


class SerialSlcan:
    """A Cereb in wired CAN mode, in slcan over its serial port: frames as (id, data) tuples."""

    def __init__(self, port, bitrate_code="8"):
        import serial

        self.ser = serial.Serial()
        self.ser.port = port
        self.ser.timeout = 0.05
        self.ser.open()  # DTR/RTS left high: setting them low first resets a C3/C5 carrier
        self.frames = queue.Queue()
        self.errors = 0  # BEL replies: a refused command or frame
        self.write_lock = threading.Lock()
        self.stop = threading.Event()
        self.thread = threading.Thread(target=self._reader, daemon=True)
        self.thread.start()
        self.write(f"\r\r\rC\rS{bitrate_code}\rO\r")
        time.sleep(0.2)
        self.errors = 0

    def _reader(self):
        line = bytearray()
        while not self.stop.is_set():
            for b in self.ser.read(self.ser.in_waiting or 1):
                if b == 0x07:
                    self.errors += 1
                elif b == 0x0D:
                    if line[:1] == b"t" and len(line) >= 5:  # standard data frames only
                        n = int(line[4:5], 16)
                        try:
                            self.frames.put((int(line[1:4], 16), bytes.fromhex(line[5:5 + 2 * n].decode())))
                        except ValueError:
                            pass
                    line.clear()
                elif b != 0x0A:
                    line.append(b)

    def write(self, text):
        with self.write_lock:
            self.ser.write(text.encode())

    def send_batch(self, frames):
        self.write("".join(f"t{i:03X}{len(d):X}{d.hex().upper()}\r" for i, d in frames))

    def recv(self, timeout):
        try:
            return self.frames.get(timeout=timeout)
        except queue.Empty:
            return None

    def close(self):
        self.write("C\r")
        self.stop.set()
        self.thread.join(timeout=1)
        self.ser.close()


class PythonCanBus:
    """Any python-can bus (e.g. SocketCAN), with the same (id, data) interface."""

    def __init__(self, interface, channel):
        import can

        self.can = can
        self.bus = can.Bus(interface=interface, channel=channel)
        self.errors = 0

    def send_batch(self, frames):
        for i, d in frames:
            try:
                self.bus.send(self.can.Message(arbitration_id=i, data=d, is_extended_id=False))
            except self.can.CanError:
                self.errors += 1

    def recv(self, timeout):
        m = self.bus.recv(timeout)
        if m is None or m.is_extended_id or m.is_remote_frame:
            return None
        return m.arbitration_id, bytes(m.data)

    def close(self):
        self.bus.shutdown()


def open_bus(channel, interface="slcan"):
    """A serial port as SerialSlcan, anything else through python-can (`interface`)."""
    return SerialSlcan(channel) if interface == "slcan" else PythonCanBus(interface, channel)


class FakePiper:
    def __init__(self, bus, firmware=None):
        self.bus = bus
        self.firmware = (firmware or FAKE_FIRMWARE).encode()
        self.lock = threading.Lock()
        self.joints = [0] * 6  # 0.001 deg
        self.joint_targets = [0] * 6
        self.gripper = 0  # 0.001 mm
        self.gripper_target = 0
        self.ctrl_mode = 0x00  # standby until MotionCtrl_2
        self.move_mode = 0x00
        self.enabled = [False] * 6
        self.stop = threading.Event()
        self.counts = {"commands": 0, "queries": 0, "sent": 0}
        self.out = []  # frames queued by send(), written together by flush()
        self.out_lock = threading.Lock()

    def send(self, can_id, data):
        with self.out_lock:
            self.out.append((can_id, bytes(data)))

    def flush(self):
        with self.out_lock:
            frames, self.out = self.out, []
        if frames:
            self.bus.send_batch(frames)
            self.counts["sent"] += len(frames)

    # --- commands and queries from piper_sdk -----------------------------------------------
    def handle(self, frame):
        i, d = frame[0], frame[1].ljust(8, b"\0")
        with self.lock:
            if i == 0x151:  # MotionCtrl_2: ctrl_mode, move_mode, speed %, mit_mode
                self.ctrl_mode, self.move_mode = d[0], d[1]
                self.counts["commands"] += 1
            elif 0x155 <= i <= 0x157:  # JointCtrl: two big-endian int32 joints, 0.001 deg
                k = (i - 0x155) * 2
                self.joint_targets[k], self.joint_targets[k + 1] = struct.unpack(">ii", d)
                self.counts["commands"] += 1
            elif i == 0x159:  # GripperCtrl: int32 0.001 mm, int16 effort, status, set_zero
                self.gripper_target = struct.unpack(">i", d[:4])[0]
                self.counts["commands"] += 1
            elif i == 0x471:  # motor enable/disable: motor number (7 = all), 0x02 on, 0x01 off
                on = d[1] == 0x02
                for m in range(6):
                    if d[0] in (m + 1, 7, 0xFF):
                        self.enabled[m] = on
                self.counts["commands"] += 1
        if i == 0x4AF and d[0] == 0x01:  # firmware query
            self.counts["queries"] += 1
            text = self.firmware.ljust(8 * ((len(self.firmware) + 7) // 8), b"\0")
            for k in range(0, len(text), 8):
                self.send(0x4AF, text[k:k + 8])
        elif i == 0x472:  # motor limits query: motor number, 0x01 angle/speed or 0x02 acc
            self.counts["queries"] += 1
            motors = range(1, 7) if d[0] in (0xFF, 0x07) else [d[0]]
            for m in motors:
                if not 1 <= m <= 6:
                    continue
                if d[1] == 0x02:
                    self.send(0x47C, struct.pack(">BH", m, MAX_ACC).ljust(8, b"\0"))
                else:
                    hi, lo, spd = JOINT_LIMITS[m - 1]
                    self.send(0x473, struct.pack(">BhhH", m, hi, lo, spd).ljust(8, b"\0"))

    def receive_loop(self):
        while not self.stop.is_set():
            frame = self.bus.recv(0.1)
            if frame is not None:
                self.handle(frame)
                self.flush()  # a query's reply goes out at once

    # --- feedback ----------------------------------------------------------------------------
    @staticmethod
    def follow(value, target, step):
        return target if abs(target - value) <= step else value + (step if target > value else -step)

    def feedback_cycle(self, n):
        with self.lock:
            for k in range(6):
                self.joints[k] = self.follow(self.joints[k], self.joint_targets[k], int(JOINT_SPEED * FEEDBACK_PERIOD))
            self.gripper = self.follow(self.gripper, self.gripper_target, int(GRIPPER_SPEED * FEEDBACK_PERIOD))
            joints, gripper = list(self.joints), self.gripper
            ctrl_mode, move_mode, enabled = self.ctrl_mode, self.move_mode, list(self.enabled)
        # status: ctrl_mode, arm_status (0 = normal), mode_feed, teach, motion (0 = reached), traj, err
        moving = any(abs(t - j) > 0 for t, j in zip(self.joint_targets, joints))
        self.send(0x2A1, [ctrl_mode, 0x00, move_mode, 0x00, 0x01 if moving else 0x00, 0x00, 0x00, 0x00])
        for k in range(3):
            self.send(0x2A2 + k, bytes(8))  # end pose: no kinematics here
        for k in range(3):
            self.send(0x2A5 + k, struct.pack(">ii", joints[2 * k], joints[2 * k + 1]))
        self.send(0x2A8, struct.pack(">ihBB", gripper, 0, 0x40 if enabled[5] else 0x00, 0))
        for m in range(6):  # speed 0.001 rad/s, current 0.001 A, position (encoder counts)
            self.send(0x251 + m, struct.pack(">hhi", 0, 100, joints[m]))
        if n % LOW_SPEED_EVERY == 0:
            for m in range(6):  # voltage 0.1 V, driver temp, motor temp, status (bit 6 = enabled), bus current
                self.send(0x261 + m, struct.pack(">hhbBH", 240, 35, 30, 0x40 if enabled[m] else 0x00, 500))
        self.flush()

    def feedback_loop(self):
        n, t_next = 0, time.perf_counter()
        while not self.stop.is_set():
            self.feedback_cycle(n)
            n += 1
            t_next += FEEDBACK_PERIOD
            delay = t_next - time.perf_counter()
            if delay > 0:
                time.sleep(delay)
            else:
                t_next = time.perf_counter()  # fell behind: don't burst to catch up

    def run(self, seconds=None):
        threads = [threading.Thread(target=f, daemon=True) for f in (self.receive_loop, self.feedback_loop)]
        for t in threads:
            t.start()
        try:
            end = None if seconds is None else time.monotonic() + seconds
            while not self.stop.is_set() and (end is None or time.monotonic() < end):
                time.sleep(0.1)
        except KeyboardInterrupt:
            pass
        self.stop.set()
        for t in threads:
            t.join(timeout=1)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("channel", help="serial port of a Cereb in wired CAN mode, or a SocketCAN name")
    ap.add_argument("--interface", default="slcan",
                    help="slcan (a serial port, the default) or a python-can interface such as socketcan")
    ap.add_argument("--firmware", default=FAKE_FIRMWARE,
                    help=f"firmware string to report (default {FAKE_FIRMWARE}: test_piper_sdk.py only commands an arm reporting it)")
    ap.add_argument("--seconds", type=float, help="stop after this long (default: until Ctrl-C)")
    args = ap.parse_args()
    bus = open_bus(args.channel, args.interface)
    try:
        arm = FakePiper(bus, args.firmware)
        print(f"fake PiPER on {args.channel} ({args.interface}), firmware {args.firmware}; Ctrl-C to stop")
        arm.run(args.seconds)
        print("fake PiPER:", arm.counts, "refused by the bus:", bus.errors)
    finally:
        bus.close()


if __name__ == "__main__":
    main()
