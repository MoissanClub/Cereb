#!/usr/bin/env python3
"""Live view of a paired-mode pair through a Hub in `monitor` mode (docs/architecture.md §6.5).

The monitor Hub passively captures the nodes' ESP-NOW traffic and forwards each packet to the
PC verbatim. This decodes the leader's pose (MSG_PAIRED_POSE) and the follower's state
(MSG_PAIRED_FEEDBACK: position, signed load, signed speed), and prints once a second:
  - per joint: leader pose, follower position (lerobot-normalized: -100..100, gripper 0..100),
    their difference, and the follower's signed load and speed (raw servo units)
  - packet rates and how many were missed (from the sequence numbers)

    cereb-paired-monitor [--hub-port PORT|MAC] [--seconds 0] [--log run.csv] [--quiet]

--log appends one CSV row per second (wall-clock time, rates, misses that second and in total,
and every joint's leader/follower/load/speed), so a long run can be charted afterwards.
--quiet prints only a one-line summary every 60s instead of the full table each second.
"""
import argparse
import csv
import datetime
import os
import struct
import sys
import time

import serial

from cereb.ports import HUB_PORT_HELP, resolve_hub_port

from cereb.hub_serial import HOST_SERIAL_BAUD, FrameDecoder, check_hub_mode, describe_hub, query_hub_info

MSG_PAIRED_POSE, MSG_PAIRED_FEEDBACK, MSG_HEARTBEAT = 0x02, 0x03, 0x01
PROTOCOL_VERSION = 4  # must match firmware/include/config.h
HEADER = struct.Struct("<BBBI")      # PacketHeader: msg_type, protocol_version, group, timestamp_us
HEADER_LEN = HEADER.size + 4 + 1     # + sequence_id + joint_count
NAMES = ["pan", "lift", "elbow", "wflex", "wroll", "grip"]


class Stream:
    def __init__(self):
        self.count = self.missed = 0
        self.last_seq = None

    def saw(self, seq):
        if self.last_seq is not None and seq > self.last_seq + 1:
            self.missed += seq - self.last_seq - 1
        self.last_seq = seq
        self.count += 1


def decode(payload):
    msg_type, version, _group, _ts = HEADER.unpack_from(payload)
    seq, count = struct.unpack_from("<IB", payload, HEADER.size)
    if msg_type == MSG_PAIRED_POSE:
        pos = struct.unpack_from(f"<{count}h", payload, HEADER_LEN)
        return msg_type, version, seq, [p / 100 for p in pos], None
    if msg_type == MSG_PAIRED_FEEDBACK:
        vals = struct.unpack_from("<" + "hhh" * count, payload, HEADER_LEN)
        return (msg_type, version, seq, [vals[3 * i] / 100 for i in range(count)],
                ([vals[3 * i + 1] for i in range(count)], [vals[3 * i + 2] for i in range(count)]))
    return msg_type, version, seq, None, None


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--hub-port", help=HUB_PORT_HELP)
    p.add_argument("--baud", type=int, default=HOST_SERIAL_BAUD, help="Hub USB serial speed")
    p.add_argument("--seconds", type=float, default=0, help="stop after this long (0 = until Ctrl+C)")
    p.add_argument("--log", help="append a per-second CSV record to this file")
    p.add_argument("--quiet", action="store_true", help="print a summary line every 60s only")
    a = p.parse_args()
    log = writer = None
    if a.log:
        new = not os.path.exists(a.log) or os.path.getsize(a.log) == 0
        log = open(a.log, "a", newline="")
        writer = csv.writer(log)
        if new:
            writer.writerow(["wall_time", "elapsed_s", "pose_per_s", "fb_per_s", "pose_missed_1s",
                             "fb_missed_1s", "pose_missed_total", "fb_missed_total"]
                            + [f"{k}_{n}" for k in ("L", "F", "load", "spd") for n in NAMES])
    port = resolve_hub_port(a.hub_port)
    hub = serial.Serial(port, a.baud, timeout=0.05)
    dec = FrameDecoder()
    info = query_hub_info(hub, dec)
    if info:
        print(f"Hub: {port} ({describe_hub(info)})", flush=True)
    check_hub_mode(info, port, "monitor", "cereb-paired-monitor")
    pose, fb = Stream(), Stream()
    leader = follower = load = speed = None
    bad_version = set()
    t0 = last_print = time.monotonic()
    pose_c0 = fb_c0 = pose_m0 = fb_m0 = 0
    tick = 0
    try:
        while not a.seconds or time.monotonic() - t0 < a.seconds:
            chunk = hub.read(4096)
            for msg_type, _idx, payload in dec.feed(chunk) if chunk else []:
                if msg_type not in (MSG_PAIRED_POSE, MSG_PAIRED_FEEDBACK) or len(payload) < HEADER_LEN:
                    continue
                mt, version, seq, positions, extra = decode(payload)
                if version != PROTOCOL_VERSION:
                    bad_version.add(version)
                    continue
                if mt == MSG_PAIRED_POSE:
                    pose.saw(seq); leader = positions
                else:
                    fb.saw(seq); follower, (load, speed) = positions, extra
            now = time.monotonic()
            if now - last_print >= 1.0:
                dt = now - last_print
                line = f"[{now - t0:6.1f}s] pose {(pose.count - pose_c0) / dt:4.0f}/s (missed {pose.missed})  " \
                       f"feedback {(fb.count - fb_c0) / dt:4.0f}/s (missed {fb.missed})"
                if bad_version:
                    line += f"  [ignored packets with protocol version {sorted(bad_version)}: reflash those nodes]"
                tick += 1
                if writer:
                    joints = lambda v: list(v) if v else [""] * len(NAMES)
                    writer.writerow([datetime.datetime.now().isoformat(timespec="seconds"),
                                     f"{now - t0:.1f}", f"{(pose.count - pose_c0) / dt:.1f}",
                                     f"{(fb.count - fb_c0) / dt:.1f}", pose.missed - pose_m0,
                                     fb.missed - fb_m0, pose.missed, fb.missed]
                                    + joints(leader) + joints(follower) + joints(load) + joints(speed))
                    log.flush()
                if not a.quiet or tick % 60 == 0:
                    print(line)
                if a.quiet:
                    pass  # summary line only
                elif leader and follower:
                    print("   " + "  ".join(f"{n:>5s}" for n in NAMES[:len(leader)]))
                    print("   L " + " ".join(f"{v:6.1f}" for v in leader))
                    print("   F " + " ".join(f"{v:6.1f}" for v in follower))
                    print("  dF " + " ".join(f"{f - l:6.1f}" for l, f in zip(leader, follower)))
                    print("load " + " ".join(f"{v:6d}" for v in load))
                    print(" spd " + " ".join(f"{v:6d}" for v in speed))
                elif leader:
                    print("   L " + " ".join(f"{v:6.1f}" for v in leader) + "   (no follower feedback yet)")
                sys.stdout.flush()
                last_print, pose_c0, fb_c0 = now, pose.count, fb.count
                pose_m0, fb_m0 = pose.missed, fb.missed
    except KeyboardInterrupt:
        pass
    finally:
        if log:
            log.close()


if __name__ == "__main__":
    main()
