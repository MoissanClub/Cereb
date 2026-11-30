#!/usr/bin/env python3
"""Latency benchmark for wired, wireless and paired mode, with the arms standing still.

bus: times servo transactions from the PC through a serial port -- a node's USB port in wired
mode, or a cereb-wireless-bridge PTY in wireless mode (PC -> Hub -> ESP-NOW -> node), so both
modes run the same code. Needs scservo_sdk (the lerobot venv has it).

    bench_latency.py bus --leader PORT [--follower PORT] --test single|sync|step [--rate 50] [--samples 1000]

  single  ping + 2-byte Present_Position read of one servo (the floor)
  sync    6-servo sync read of Present_Position on the leader (lerobot's per-step read)
  step    leader sync read, then follower sync read (both arms' state per step)

Read-only: nothing is ever written to a servo. (A Goal_Position write also turns torque on, and
after a power cycle the register holds 0, not the present position -- so writing it "back" moves
the arm.)

paired: no PC in the loop. Asks both nodes for their status line every second (round_trip_us,
the ESP-NOW round trip each node measures from its 1 Hz heartbeat), and records the leader's
poses and the follower's feedback as a monitor-mode Hub captures them, timestamped on arrival
at the PC. The follower applies the newest pose on its own 50 Hz tick and then sends feedback,
so "pose -> next feedback" bounds the time from a pose going on air to the follower writing it.
Newer firmware writes each pose as it arrives and reports that time on its status line, which is
summarized too.

    bench_latency.py paired --hub-port PORT --leader-port PORT [--leader-baud 921600] \\
                            --follower-port PORT [--seconds 300] [--warmup 30]

Each run prints median/p95/p99/max and writes the raw samples to --csv if given.
"""
import argparse
import csv
import re
import statistics
import struct
import sys
import threading
import time

import serial

ADDR_PRESENT_POSITION = 56


def pct(values, p):
    s = sorted(values)
    return s[min(len(s) - 1, int(round(p / 100 * (len(s) - 1))))]


def summary(label, values_ms, failed=0):
    if not values_ms:
        return f"{label}: no samples, {failed} failed"
    return (f"{label}: n={len(values_ms)} failed={failed} median={statistics.median(values_ms):.2f} "
            f"p95={pct(values_ms, 95):.2f} p99={pct(values_ms, 99):.2f} max={max(values_ms):.2f} "
            f"min={min(values_ms):.2f} ms")


def write_csv(path, header, rows):
    if not path:
        return
    with open(path, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(header)
        w.writerows(rows)


def open_quiet(port, baud, timeout=0.1):
    """Open with DTR/RTS cleared. On Linux the open itself still pulses them, which resets the C3s
    (USB-JTAG) and the HAT (CH343 auto-reset) -- hence paired's --warmup."""
    s = serial.Serial()
    s.port, s.baudrate, s.timeout = port, baud, timeout
    s.dtr = s.rts = False
    s.open()
    return s


# --- bus: wired and wireless ---

def run_bus(a):
    from scservo_sdk import COMM_SUCCESS, GroupSyncRead, PacketHandler, PortHandler

    ids = list(range(1, a.joints + 1))
    ph = PacketHandler(0)

    def open_port(name):
        port = PortHandler(name)
        if not port.openPort() or not port.setBaudRate(a.baud):
            sys.exit(f"cannot open {name}")
        return port

    leader = open_port(a.leader)
    follower = open_port(a.follower) if a.follower else None
    time.sleep(a.settle)  # opening a node's USB port resets it: wait out its boot
    reader = GroupSyncRead(leader, ph, ADDR_PRESENT_POSITION, 2)
    for i in ids:
        reader.addParam(i)

    follower_reader = None
    if a.test == "step":
        if not follower:
            sys.exit("--test step needs --follower")
        follower_reader = GroupSyncRead(follower, ph, ADDR_PRESENT_POSITION, 2)
        for i in ids:
            follower_reader.addParam(i)

    def once():
        if a.test == "single":
            _, res, _ = ph.ping(leader, a.servo)
            if res != COMM_SUCCESS:
                return False
            _, res, _ = ph.read2ByteTxRx(leader, a.servo, ADDR_PRESENT_POSITION)
            return res == COMM_SUCCESS
        if reader.txRxPacket() != COMM_SUCCESS:
            return False
        if a.test == "step":
            return follower_reader.txRxPacket() == COMM_SUCCESS
        return True

    for _ in range(10):  # warm-up, not counted
        once()
    period = 1.0 / a.rate if a.rate else 0
    rows, ok_ms, failed = [], [], 0
    next_t = time.perf_counter()
    for n in range(a.samples):
        if period:
            next_t += period
            delay = next_t - time.perf_counter()
            if delay > 0:
                time.sleep(delay)
        t0 = time.perf_counter()
        ok = once()
        ms = (time.perf_counter() - t0) * 1000
        rows.append([n, f"{ms:.3f}", int(ok)])
        if ok:
            ok_ms.append(ms)
        else:
            failed += 1
    label = f"{a.label or a.test} ({a.test}, {a.rate or 'max'} Hz)"
    print(summary(label, ok_ms, failed), flush=True)
    write_csv(a.csv, ["n", "ms", "ok"], rows)


# --- paired ---

MSG_PAIRED_POSE, MSG_PAIRED_FEEDBACK = 0x02, 0x03
HEADER = struct.Struct("<BBBIIB")  # msg_type, version, group, timestamp_us, sequence_id, joint_count
RTT_RE = re.compile(rb"\[status\].*paired (leader|follower).*round_trip_us=(-?\d+)")


def poll_status(port, baud, stop, out, raw_log):
    s = open_quiet(port, baud)
    buf = b""
    last = None
    next_ask = time.monotonic()
    while not stop.is_set():
        if time.monotonic() >= next_ask:
            s.write(b"status\n")
            next_ask += 1.0
        buf += s.read(4096)
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1)
            raw_log.append(line.decode(errors="replace").rstrip())
            m = RTT_RE.search(line)
            if m:
                v = int(m.group(2))
                if v > 0 and v != last:  # 0 until the first heartbeat reply  # once per heartbeat; a repeat is the same sample
                    out.append((time.monotonic(), v))
                    last = v
    s.close()


def run_paired(a):
    sys.path.insert(0, __file__.rsplit("/experiments/", 1)[0])
    from cereb.hub_serial import HOST_SERIAL_BAUD, FrameDecoder

    stop = threading.Event()
    mono0 = time.monotonic()
    rtt = {"leader": [], "follower": []}
    logs = {"leader": [], "follower": [], "hub": []}
    threads = [threading.Thread(target=poll_status, args=(a.leader_port, a.leader_baud, stop, rtt["leader"], logs["leader"])),
               threading.Thread(target=poll_status, args=(a.follower_port, a.follower_baud, stop, rtt["follower"], logs["follower"]))]
    for t in threads:
        t.start()

    hub = open_quiet(a.hub_port, HOST_SERIAL_BAUD, timeout=0.01)
    dec = FrameDecoder()
    events = []  # (pc_time, msg_type, seq)
    hub_text = b""  # the Hub's own log lines, between the binary frames
    t0 = time.perf_counter()
    try:
        while time.perf_counter() - t0 < a.warmup + a.seconds:
            # Only what's already there: read(n) waits out the timeout for n bytes, which would
            # quantize the arrival times to it.
            chunk = hub.read(max(1, hub.in_waiting))
            now = time.perf_counter()
            hub_text = (hub_text + chunk)[-4096:]
            for m in re.finditer(rb"\[(radio|hub)\][ -~]*\n", hub_text):
                logs["hub"].append(m.group(0).decode().rstrip())
            hub_text = hub_text[hub_text.rfind(b"\n") + 1:]
            for msg_type, _idx, payload in dec.feed(chunk) if chunk else []:
                if msg_type in (MSG_PAIRED_POSE, MSG_PAIRED_FEEDBACK) and len(payload) >= HEADER.size:
                    seq = HEADER.unpack_from(payload)[4]
                    events.append((now - t0, msg_type, seq))
    finally:
        stop.set()
        for t in threads:
            t.join()

    # Opening the ports reset the boards: count only after they re-paired and the Hub found them.
    events = [e for e in events if e[0] >= a.warmup]
    for role in rtt:
        rtt[role] = [(t, v) for t, v in rtt[role] if t - mono0 >= a.warmup]
    poses = [(t, s) for t, m, s in events if m == MSG_PAIRED_POSE]
    fbs = [(t, s) for t, m, s in events if m == MSG_PAIRED_FEEDBACK]

    def missed(stream):
        return sum(max(0, b[1] - a_[1] - 1) for a_, b in zip(stream, stream[1:]))

    def gaps(stream):
        return [(b[0] - a_[0]) * 1000 for a_, b in zip(stream, stream[1:])]

    # pose -> the follower's next feedback (both as captured by the Hub)
    p2f, j = [], 0
    for tp, _ in poses:
        while j < len(fbs) and fbs[j][0] <= tp:
            j += 1
        if j < len(fbs):
            p2f.append((fbs[j][0] - tp) * 1000)

    # A follower can settle on a channel next to the leader's and still pair (the channels
    # overlap), losing packets: check both ended up on the same one.
    chans = {r: sorted({int(m.group(1)) for line in logs[r][-20:]
                        for m in [re.search(r"channel (\d+), paired", line)] if m})
             for r in logs}
    same = chans["leader"] == chans["follower"] and len(chans["leader"]) == 1
    print(f"paired, {a.seconds:.0f} s: poses {len(poses)} (missed {missed(poses)}), "
          f"feedback {len(fbs)} (missed {missed(fbs)}); channel leader {chans['leader']} "
          f"follower {chans['follower']}{'' if same else '  <-- NOT THE SAME CHANNEL'}")
    for role in ("leader", "follower"):
        print(summary(f"  {role} ESP-NOW round trip", [v / 1000 for _, v in rtt[role]]))
    print(summary("  pose gap at Hub", gaps(poses)))
    print(summary("  feedback gap at Hub", gaps(fbs)))
    print(summary("  pose -> next follower feedback", p2f))
    # Firmware that writes each pose on arrival reports that time itself (status line, per interval).
    applied = [tuple(int(v) for v in m.groups()) for line in logs["follower"][-max(1, int(a.seconds)):]
               for m in [re.search(r"pose to servo avg (\d+) us max (\d+) us", line)] if m and m.group(1) != "0"]
    if applied:
        print(f"  pose arrival -> follower servo write: avg {statistics.mean(v[0] for v in applied) / 1000:.2f} ms, "
              f"max {max(v[1] for v in applied) / 1000:.2f} ms (follower's own timing, {len(applied)} intervals)")
    write_csv(a.csv, ["pc_s", "msg_type", "seq"], [[f"{t:.6f}", m, s] for t, m, s in events])
    if a.csv:
        write_csv(a.csv.replace(".csv", "-rtt.csv"), ["role", "pc_s", "round_trip_us"],
                  [[r, f"{t:.3f}", v] for r in rtt for t, v in rtt[r]])
        for r in logs:
            with open(a.csv.replace(".csv", f"-{r}.log"), "w") as f:
                f.write("\n".join(logs[r]) + "\n")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    b = sub.add_parser("bus")
    b.add_argument("--leader", required=True, help="leader port (node USB port, or bridge PTY)")
    b.add_argument("--follower", help="follower port, for --test step")
    b.add_argument("--test", choices=("single", "sync", "step"), required=True)
    b.add_argument("--baud", type=int, default=1_000_000)
    b.add_argument("--joints", type=int, default=6)
    b.add_argument("--servo", type=int, default=6, help="servo ID for --test single")
    b.add_argument("--samples", type=int, default=1000)
    b.add_argument("--rate", type=float, default=50, help="Hz; 0 = back to back")
    b.add_argument("--settle", type=float, default=6, help="seconds to wait after opening the ports")
    b.add_argument("--label", default="")
    b.add_argument("--csv")
    pr = sub.add_parser("paired")
    pr.add_argument("--hub-port", required=True)
    pr.add_argument("--leader-port", required=True)
    pr.add_argument("--leader-baud", type=int, default=115200)
    pr.add_argument("--follower-port", required=True)
    pr.add_argument("--follower-baud", type=int, default=115200)
    pr.add_argument("--seconds", type=float, default=300, help="measured time, after --warmup")
    pr.add_argument("--warmup", type=float, default=30, help="seconds discarded while the boards reboot and re-pair")
    pr.add_argument("--csv")
    a = p.parse_args()
    run_bus(a) if a.cmd == "bus" else run_paired(a)


if __name__ == "__main__":
    main()
