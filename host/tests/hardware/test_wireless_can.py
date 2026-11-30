#!/usr/bin/env python3
"""CAN Phase 2, wireless CAN (docs/wireless-can.md): a node in wireless CAN mode, reached through
the Hub and cereb-wireless-bridge's slcan PTY, against a board in wired CAN mode on the same bus,
attached with slcand as a SocketCAN interface.

    PC -- bridge PTY -- Hub ~~ESP-NOW~~ A (wireless, CAN) ==CAN== B (wired, CAN) -- slcand canX -- PC

Setup:
  - Hub in bridge mode on this PC; cereb-wireless-bridge running (A shows up as /tmp/cereb/can-XXXX);
  - A: Motor bus CAN, Mode Wireless, same group as the Hub; B: Motor bus CAN, Mode Wired, attached
    with `sudo tools/slcan_up.sh B_PORT can0`;
  - J6 to J6 (CAN-H, CAN-L, GND), JP5 closed on both.

    python3 test_wireless_can.py /tmp/cereb/can-BBA8 can0 [--seconds 10]

Checks:
  - commands through the PTY: version, serial number, counters, a frame while closed refused;
  - frames both ways at 1 Mbit/s: standard and extended IDs at their limits, every length 0-8,
    remote frames, byte for byte;
  - timestamps (Z1) on frames from the node;
  - load at an AgileX PiPER's rate: the PTY sends 1,000 frames/s (5 per 5 ms cycle, written
    together, as one control cycle's commands), B 3,040 frames/s (a burst per 5 ms cycle, as the
    arm's feedback), both at once; every frame arrives, in order, with the one-way latency each
    way, and no drop counter moves.
"""

import argparse
import json
import multiprocessing as mp
import os
import select
import socket
import struct
import sys
import time
import tty

FMT = "=IB3x8s"
EFF = socket.CAN_EFF_FLAG
RTR = socket.CAN_RTR_FLAG
CYCLE_S = 0.005
COMMAND_IDS = [0x151, 0x155, 0x156, 0x157, 0x159]
FEEDBACK_IDS = [*range(0x2A1, 0x2A9), *range(0x251, 0x257)]  # every cycle: 14 frames
LOW_SPEED_IDS = list(range(0x261, 0x267))                       # every 5th cycle: 6 more
WARMUP_S = 1.0
DROP_KEYS_NODE = ["tx_failed", "rx_missed", "rx_overrun", "bus_off_count", "to_pc_dropped",
                  "offline_dropped", "from_pc_gaps", "tx_rejected", "tx_dropped"]
DROP_KEYS_BRIDGE = ["gaps_from_node", "stale_from_node", "pty_dropped", "rejected_closed"]

failures = 0


def check(ok, what, detail=""):
    global failures
    print(f"{'PASS' if ok else 'FAIL'}  {what}" + (f"  ({detail})" if detail else ""), flush=True)
    failures += 0 if ok else 1


class Pty:
    """The bridge's slcan PTY, raw."""

    def __init__(self, path):
        self.fd = os.open(path, os.O_RDWR | os.O_NOCTTY)
        tty.setraw(self.fd)
        self.buf = b""

    def write(self, data):
        os.write(self.fd, data)

    def lines(self, n, timeout=2.0, prefix=None):
        """The next n reply lines (CR- or BEL-ended), optionally only those starting with prefix."""
        out, end = [], time.monotonic() + timeout
        while len(out) < n and time.monotonic() < end:
            while True:
                i = min([j for j in (self.buf.find(b"\r"), self.buf.find(b"\a")) if j >= 0], default=-1)
                if i < 0:
                    break
                line, self.buf = self.buf[:i + 1], self.buf[i + 1:]
                if prefix is None or line.startswith(prefix):
                    out.append(line)
            if len(out) < n and select.select([self.fd], [], [], 0.05)[0]:
                self.buf += os.read(self.fd, 65536)
        return out

    def command(self, cmd, timeout=2.0):
        self.write(cmd + b"\r")
        r = self.lines(1, timeout)
        return r[0] if r else None

    def drain(self):
        while select.select([self.fd], [], [], 0.1)[0]:
            os.read(self.fd, 65536)
        self.buf = b""


def can_socket(iface):
    s = socket.socket(socket.AF_CAN, socket.SOCK_RAW, socket.CAN_RAW)
    s.bind((iface,))
    s.settimeout(0.1)
    return s


def pack(can_id, ext, rtr, data, dlc=None):
    return struct.pack(FMT, can_id | (EFF if ext else 0) | (RTR if rtr else 0),
                       len(data) if dlc is None else dlc, data.ljust(8, b"\0"))


def unpack(raw):
    can_id, dlc, data = struct.unpack(FMT, raw)
    ext, rtr = bool(can_id & EFF), bool(can_id & RTR)
    return can_id & (0x1FFFFFFF if ext else 0x7FF), ext, rtr, dlc, data[:dlc] if not rtr else b""


def slcan_line(can_id, ext, rtr, data, dlc=None):
    kind = (b"R" if rtr else b"T") if ext else (b"r" if rtr else b"t")
    n = len(data) if dlc is None else dlc
    return kind + (b"%08X" if ext else b"%03X") % can_id + b"%d" % n + (b"" if rtr else data.hex().upper().encode()) + b"\r"


def parse_line(line):
    kind = line[:1]
    ext, rtr = kind in (b"T", b"R"), kind in (b"r", b"R")
    n = 8 if ext else 3
    can_id, dlc = int(line[1:1 + n], 16), int(line[1 + n:2 + n])
    data = b"" if rtr else bytes.fromhex(line[2 + n:2 + n + 2 * dlc].decode())
    rest = line[2 + n + (0 if rtr else 2 * dlc):].rstrip(b"\r")
    return can_id, ext, rtr, dlc, data, (int(rest, 16) if rest else None)


def counters(pty):
    r = pty.command(b"?")
    return json.loads(r[1:-1]) if r and r.startswith(b"?{") else None


SAMPLES = [(0x000, False, False, b""), (0x7FF, False, False, bytes(range(8))),
           (0x123, False, False, b"\xDE\xAD\xBE\xEF"), (0x0, True, False, b"\x01"),
           (0x1FFFFFFF, True, False, b"\xFF" * 8), (0x12345678, True, False, b"\x55\xAA"),
           (0x321, False, True, b"", 4), (0x1ABCDEF, True, True, b"", 8)] + \
          [(0x100 + n, False, False, bytes(range(n))) for n in range(9)]


def test_commands(pty):
    pty.drain()
    pty.command(b"C")
    check(pty.command(b"V") == b"V0101\r", "version")
    n = pty.command(b"N")
    check(n is not None and n.startswith(b"N") and len(n) == 6, "serial number", repr(n))
    c = counters(pty)
    check(c is not None and c.get("node") is not None, "counters from the bridge and the node",
          f"node state {c and c['node'] and c['node']['state']}")
    check(pty.command(b"t1230") == b"\a", "a frame while closed is refused")
    check(pty.command(b"X") == b"\a", "an unknown command is refused")


def test_frames(pty, sock):
    check(pty.command(b"S8") == b"\r" and pty.command(b"O") == b"\r", "open at 1 Mbit/s")
    ok_out, bad = 0, []
    for s in SAMPLES:
        can_id, ext, rtr, data = s[:4]
        dlc = s[4] if len(s) > 4 else None
        pty.write(slcan_line(can_id, ext, rtr, data, dlc))
        try:
            got = unpack(sock.recv(16))
        except socket.timeout:
            got = None
        want = (can_id, ext, rtr, len(data) if dlc is None else dlc, data)
        if got == want:
            ok_out += 1
        else:
            bad.append((want, got))
    check(ok_out == len(SAMPLES), f"PTY -> bus: {ok_out}/{len(SAMPLES)} frames byte for byte", repr(bad[:2]) if bad else "")
    pty.lines(len(SAMPLES), prefix=b"z")  # the z/Z answers
    ok_in, bad = 0, []
    for s in SAMPLES:
        can_id, ext, rtr, data = s[:4]
        dlc = s[4] if len(s) > 4 else None
        sock.send(pack(can_id, ext, rtr, data, dlc))
        got = pty.lines(1, prefix=(b"T", b"t", b"R", b"r"))
        want = (can_id, ext, rtr, len(data) if dlc is None else dlc, data, None)
        if got and parse_line(got[0]) == want:
            ok_in += 1
        else:
            bad.append((want, got))
    check(ok_in == len(SAMPLES), f"bus -> PTY: {ok_in}/{len(SAMPLES)} frames byte for byte", repr(bad[:2]) if bad else "")
    check(pty.command(b"C") == b"\r", "close")


def test_timestamps(pty, sock):
    pty.drain()
    ok = pty.command(b"Z1") == b"\r" and pty.command(b"O") == b"\r"
    stamps = []
    for i in range(3):
        sock.send(pack(0x2A1, False, False, bytes([i])))
        got = pty.lines(1, prefix=b"t")
        stamps.append(parse_line(got[0])[5] if got else None)
        time.sleep(0.05)
    good = ok and all(s is not None and s < 60000 for s in stamps)
    steps = [(b - a) % 60000 for a, b in zip(stamps, stamps[1:])] if good else []
    check(good and all(40 <= d <= 80 for d in steps), "timestamps (Z1) from the node, 50 ms apart", f"{stamps}")
    pty.command(b"C")
    pty.command(b"Z0")


def stats(lat):
    if not lat:
        return "no samples"
    lat = sorted(lat)
    q = lambda p: lat[min(len(lat) - 1, int(p * len(lat)))] / 1e6
    return f"median {q(0.5):.2f} ms, p99 {q(0.99):.2f} ms, max {lat[-1] / 1e6:.1f} ms"


def load_bus_side(iface, t0, seconds, results):
    """B: the arm's feedback in a burst per cycle; receives the commands."""
    import threading
    sock = can_socket(iface)
    lat, got, order_ok, stop = [], [0], [True], threading.Event()
    last = {}

    def reader():
        while not stop.is_set():
            try:
                can_id, ext, rtr, dlc, data = unpack(sock.recv(16))
            except socket.timeout:
                continue
            now = time.monotonic_ns()
            if can_id not in COMMAND_IDS or dlc != 8:
                continue
            sent, n = struct.unpack("<QI", data[:8] + b"\0\0\0\0")[0], None
            got[0] += 1
            if sent >= t0 + WARMUP_S * 1e9:
                lat.append(now - sent)
            if last.get(can_id, 0) > sent:
                order_ok[0] = False
            last[can_id] = sent

    th = threading.Thread(target=reader, daemon=True)
    th.start()
    sent, cycle = 0, 0
    while True:
        t = t0 / 1e9 + cycle * CYCLE_S
        if t >= t0 / 1e9 + seconds:
            break
        d = t - time.monotonic()
        if d > 0:
            time.sleep(d)
        ids = FEEDBACK_IDS + (LOW_SPEED_IDS if cycle % 5 == 0 else [])
        for can_id in ids:
            while True:
                try:
                    sock.send(pack(can_id, False, False, struct.pack("<Q", time.monotonic_ns())))
                    break
                except OSError:  # the interface's queue is full: wait for the bus
                    time.sleep(0.0002)
            sent += 1
        cycle += 1
    time.sleep(1.0)
    stop.set()
    th.join()
    results.put(("bus", {"sent": sent, "got": got[0], "lat": lat, "order": order_ok[0]}))


def load_pty_side(path, t0, seconds, results):
    """The PC program on the PTY: the commands, written together per cycle; reads the feedback."""
    import threading
    pty = Pty(path)
    lat, got, order_ok, stop = [], [0], [True], threading.Event()
    last = {}

    def reader():
        pending = b""
        while not stop.is_set():
            if not select.select([pty.fd], [], [], 0.1)[0]:
                continue
            chunk = os.read(pty.fd, 65536)
            now = time.monotonic_ns()
            lines = (pending + chunk).split(b"\r")
            pending = lines.pop()
            for line in lines:
                if not line.startswith(b"t") or len(line) != 21:
                    continue
                can_id = int(line[1:4], 16)
                sent = struct.unpack("<Q", bytes.fromhex(line[5:21].decode()))[0]
                got[0] += 1
                if sent >= t0 + WARMUP_S * 1e9:
                    lat.append(now - sent)
                if last.get(can_id, 0) > sent:
                    order_ok[0] = False
                last[can_id] = sent

    th = threading.Thread(target=reader, daemon=True)
    th.start()
    sent, cycle = 0, 0
    while True:
        t = t0 / 1e9 + cycle * CYCLE_S
        if t >= t0 / 1e9 + seconds:
            break
        d = t - time.monotonic()
        if d > 0:
            time.sleep(d)
        pty.write(b"".join(slcan_line(i, False, False, struct.pack("<Q", time.monotonic_ns())) for i in COMMAND_IDS))
        sent += len(COMMAND_IDS)
        cycle += 1
    time.sleep(1.0)
    stop.set()
    th.join()
    results.put(("pty", {"sent": sent, "got": got[0], "lat": lat, "order": order_ok[0]}))


def test_load(pty, iface, path, seconds):
    pty.drain()
    pty.command(b"S8")
    check(pty.command(b"O") == b"\r", "open for the load test")
    before = counters(pty)
    pty.drain()
    results = mp.Queue()
    t0 = time.monotonic_ns() + int(0.5e9)
    procs = [mp.Process(target=load_bus_side, args=(iface, t0, seconds, results)),
             mp.Process(target=load_pty_side, args=(path, t0, seconds, results))]
    for p in procs:
        p.start()
    out = dict(results.get(timeout=seconds + 30) for _ in procs)
    for p in procs:
        p.join()
    bus, pc = out["bus"], out["pty"]
    after = counters(pty)
    if not (before and after and before["node"] and after["node"]):
        check(False, "counters before and after the load")
        return
    d = lambda k: after["node"][k] - before["node"][k]
    bd = lambda k: after["bridge"][k] - before["bridge"][k]
    # Where each frame went. To the PC: B -> bus (board B's wired path) -> node -> radio -> PTY.
    # To the bus: PTY -> bridge -> radio -> node -> bus -> B.
    up_bus_lost = bus["sent"] - d("rx_frames")          # never reached the node: B's side
    up_radio_lost = d("rx_frames") - pc["got"]          # the node had them, the PC didn't
    down_radio_lost = bd("frames_to_node") - d("from_pc_frames")
    down_bus_lost = d("tx_frames") - bus["got"]
    print(f"      to the PC: B sent {bus['sent']}, node got {d('rx_frames')} from the bus, sent "
          f"{d('to_pc_frames')} in {d('to_pc_batches')} batches, PTY got {pc['got']}")
    print(f"      to the bus: PTY sent {pc['sent']}, bridge sent {bd('frames_to_node')} in "
          f"{bd('batches_to_node')} batches, node got {d('from_pc_frames')}, B got {bus['got']}")
    print(f"      latency PTY -> bus: {stats(bus['lat'])}")
    print(f"      latency bus -> PTY: {stats(pc['lat'])}")
    # Lost batches aren't resent (docs/wireless-can.md, section 5): allowed over the radio when
    # rare and counted as sequence gaps; nowhere else.
    for name, lost, total, gaps in (("node -> PC", up_radio_lost, d("rx_frames"), bd("gaps_from_node")),
                                    ("PC -> node", down_radio_lost, bd("frames_to_node"), d("from_pc_gaps"))):
        check(lost == 0 or (lost <= 0.001 * total and gaps > 0),
              f"radio {name}: {lost} of {total} frames lost ({100 * lost / max(1, total):.3f}%), "
              f"{gaps} batches counted missing")
    check(down_bus_lost == 0, f"node -> bus -> B: every command the node sent reached B", f"{down_bus_lost} missing")
    check(pc["sent"] == bd("frames_to_node"), "the bridge passed on every command", f"{pc['sent']} vs {bd('frames_to_node')}")
    if up_bus_lost:
        print(f"WARN  {up_bus_lost} of B's frames never reached the bus: board B's side (slcand -> USB), "
              f"not wireless CAN")
    check(bus["order"] and pc["order"], "every frame in order, each ID")
    moved = {}
    for k in DROP_KEYS_NODE:
        if k != "from_pc_gaps" and d(k):
            moved["node." + k] = d(k)
    for k in DROP_KEYS_BRIDGE:
        if k != "gaps_from_node" and bd(k):
            moved["bridge." + k] = bd(k)
    check(not moved, "no frame dropped by the node or the bridge", json.dumps(moved))
    pty.command(b"C")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("pty", help="the bridge's PTY for node A, e.g. /tmp/cereb/can-BBA8")
    ap.add_argument("iface", help="board B's SocketCAN interface (slcand), e.g. can0")
    ap.add_argument("--seconds", type=float, default=10)
    ap.add_argument("--load-only", action="store_true")
    args = ap.parse_args()
    pty = Pty(args.pty)
    sock = can_socket(args.iface)
    if not args.load_only:
        test_commands(pty)
        test_frames(pty, sock)
        test_timestamps(pty, sock)
    sock.close()
    test_load(pty, args.iface, args.pty, args.seconds)
    print(f"\n{'ALL PASSED' if failures == 0 else 'SOME FAILED'} ({failures} failures)")
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
