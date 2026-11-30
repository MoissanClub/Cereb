#!/usr/bin/env python3
"""Experiment: what does a Python bridge add to wireless CAN on the PC side? (docs/wireless-can.md,
section 1: the bridge's slcan PTY vs slcan on the Hub's own USB.)

Everything runs on the PC, no boards; three processes, timestamps from the shared monotonic
clock (each CAN frame's 8 data bytes carry its send time):

  client  stands in for slcand + piper_sdk: 1,000 command frames/s (5 per 5 ms cycle, one write
          each, as kernel slcan writes them) and reads the feedback;
  bridge  the PC half of design A: reads slcan from a PTY, batches frames (flush when 21 or
          --window-ms after the first), frames them for the Hub (C3 EB ..., MSG 0x39); and the
          reverse (decode a batch, write its slcan lines to the PTY). Same I/O pattern as
          cereb-wireless-bridge's HubLink (pyserial on the Hub's port, a reader thread);
  hub     stands in for the Hub's USB port (a PTY): counts commands, sends PiPER's 3,040
          feedback frames/s as one batch per 5 ms cycle (what the Hub would forward).

Paths:
  direct  design B's PC side: client -> tty -> hub speaking slcan. No bridge.
  bridge  design A's PC side: client -> PTY -> bridge -> tty -> hub.
The difference is what the bridge costs. The real USB link and radio are the same in both and
not included. With --window-ms 0 the bridge flushes after every read: its pure cost.

    PYTHONPATH=host python3 host/experiments/bridge_latency.py [--seconds 20]   # the sweep
    PYTHONPATH=host python3 host/experiments/bridge_latency.py --path bridge --window-ms 1 --busy 0.3

--busy F adds a thread to the bridge that computes for F of every millisecond (other nodes'
work holding the GIL). --socketcan IFACE makes the client a SocketCAN socket instead: the run
prints a PTY path and waits for `sudo tools/slcan_up.sh PATH IFACE` (the real kernel slcan).
"""

import argparse
import multiprocessing as mp
import os
import pty
import select
import socket
import struct
import sys
import threading
import time
import tty

import serial

from cereb.hub_serial import FrameDecoder, encode_frame

MSG_HUB_CAN_FRAMES = 0x39
MAX_BATCH = 21
CYCLE_S = 0.005
COMMAND_IDS = [0x151, 0x155, 0x156, 0x157, 0x159]
FEEDBACK_IDS = [*range(0x2A1, 0x2A9), *range(0x251, 0x257)]  # every cycle: 14 frames
LOW_SPEED_IDS = list(range(0x261, 0x267))                       # every 5th cycle: 6 more
WARMUP_S = 1.0
LINK_DIR = "/tmp/cereb-exp"


# --- frames: slcan text and the batch records (docs/wireless-can.md, section 2) ---

def slcan_line(can_id, data, ext=False):
    return (b"T%08X%d" if ext else b"t%03X%d") % (can_id, len(data)) + data.hex().upper().encode() + b"\r"


def parse_slcan(line):
    """(id, ext, data) for a t/T line, else None."""
    kind = line[:1]
    if kind not in (b"t", b"T"):
        return None
    n = 3 if kind == b"t" else 8
    dlc = int(line[1 + n:2 + n])
    return int(line[1:1 + n], 16), kind == b"T", bytes.fromhex(line[2 + n:2 + n + 2 * dlc].decode())


def encode_batch(seq, frames):
    out = bytearray(bytes(7))  # PacketHeader, filled in by the Hub's firmware in the real thing
    out += struct.pack("<HBB", seq & 0xFFFF, len(frames), 0)
    for can_id, ext, data in frames:
        out.append(len(data) | (0x10 if ext else 0))
        out += struct.pack("<I" if ext else "<H", can_id)
        out += data
    return bytes(out)


def decode_batch(payload):
    seq, count, _flags = struct.unpack_from("<HBB", payload, 7)
    i, frames = 11, []
    for _ in range(count):
        info = payload[i]
        ext, dlc = bool(info & 0x10), info & 0x0F
        can_id = struct.unpack_from("<I" if ext else "<H", payload, i + 1)[0]
        i += 5 if ext else 3
        frames.append((can_id, ext, payload[i:i + dlc]))
        i += dlc
    return seq, frames


def slcan_reply(line):
    """What a Cereb answers to an slcan command (only V matters to anyone)."""
    if line[:1] == b"V":
        return b"V1013\r"
    return b"\r"


def stamp():
    return struct.pack("<Q", time.monotonic_ns())


def stats(lat_ns):
    if not lat_ns:
        return {"n": 0}
    lat = sorted(lat_ns)
    pick = lambda q: lat[min(len(lat) - 1, int(q * len(lat)))] / 1e6
    return {"n": len(lat), "p50": pick(0.5), "p90": pick(0.9), "p99": pick(0.99), "p999": pick(0.999),
            "max": lat[-1] / 1e6}


def wait_until(t):
    d = t - time.monotonic()
    if d > 0:
        time.sleep(d)


# --- the three processes ---

def run_hub(fd, slcan, t0, seconds, results):
    """The Hub's USB port. slcan=True for the direct path, else Cereb frames."""
    lat, got, gaps = [], [0], [0]
    stop = threading.Event()

    def reader():
        decoder, pending, last_seq = FrameDecoder(), b"", None
        while not stop.is_set():
            if not select.select([fd], [], [], 0.1)[0]:
                continue
            chunk = os.read(fd, 65536)
            now = time.monotonic_ns()
            frames = []
            if slcan:
                lines = (pending + chunk).split(b"\r")
                pending = lines.pop()
                replies = b""
                for line in lines:
                    f = parse_slcan(line)
                    if f:
                        frames.append(f)
                    elif line:
                        replies += slcan_reply(line)
                if replies:
                    os.write(fd, replies)
            else:
                for msg_type, _node, payload in decoder.feed(chunk):
                    if msg_type == MSG_HUB_CAN_FRAMES:
                        seq, fs = decode_batch(payload)
                        if last_seq is not None and (seq - last_seq) & 0xFFFF != 1:
                            gaps[0] += 1
                        last_seq = seq
                        frames += fs
            for _id, _ext, data in frames:
                sent = struct.unpack("<Q", data)[0]
                got[0] += 1
                if sent >= t0 + WARMUP_S * 1e9:
                    lat.append(now - sent)

    th = threading.Thread(target=reader, daemon=True)
    th.start()
    sent, seq, cycle = 0, 0, 0
    t_start = t0 / 1e9
    while True:
        t = t_start + cycle * CYCLE_S
        if t >= t_start + seconds:
            break
        wait_until(t)
        ids = FEEDBACK_IDS + (LOW_SPEED_IDS if cycle % 5 == 0 else [])
        s = stamp()
        if slcan:
            os.write(fd, b"".join(slcan_line(i, s) for i in ids))
        else:
            os.write(fd, encode_frame(MSG_HUB_CAN_FRAMES, 0, encode_batch(seq, [(i, False, s) for i in ids])))
            seq += 1
        sent += len(ids)
        cycle += 1
    time.sleep(0.5)
    stop.set()
    th.join()
    results.put(("hub", {"sent": sent, "got": got[0], "gaps": gaps[0], "lat": stats(lat)}))


def run_bridge(pty_fd, hub_tty, window_s, busy, seconds, results):
    """Design A's PC half, written the way cereb-wireless-bridge would carry it."""
    ser = serial.Serial(hub_tty, timeout=0.05)
    write_lock = threading.Lock()
    stop = threading.Event()
    counts = {"to_hub_batches": 0, "to_hub_frames": 0, "to_pty_frames": 0}

    def to_hub(frames, seq):
        with write_lock:
            ser.write(encode_frame(MSG_HUB_CAN_FRAMES, 0, encode_batch(seq, frames)))
            ser.flush()
        counts["to_hub_batches"] += 1
        counts["to_hub_frames"] += len(frames)

    def pty_side():
        pending, batch, first, seq = b"", [], 0.0, 0
        while not stop.is_set():
            timeout = 0.1 if not batch else max(0.0, first + window_s - time.monotonic())
            if select.select([pty_fd], [], [], timeout)[0]:
                lines = (pending + os.read(pty_fd, 65536)).split(b"\r")
                pending = lines.pop()
                replies = b""
                for line in lines:
                    f = parse_slcan(line)
                    if f is None:
                        if line:
                            replies += slcan_reply(line)
                        continue
                    if not batch:
                        first = time.monotonic()
                    batch.append(f)
                    replies += b"z\r" if line[:1] == b"t" else b"Z\r"
                    if len(batch) == MAX_BATCH:
                        to_hub(batch, seq)
                        batch, seq = [], seq + 1
                if replies:
                    os.write(pty_fd, replies)
            if batch and time.monotonic() - first >= window_s:
                to_hub(batch, seq)
                batch, seq = [], seq + 1

    def hub_side():
        decoder = FrameDecoder()
        while not stop.is_set():
            chunk = ser.read(1)
            if chunk and ser.in_waiting:
                chunk += ser.read(ser.in_waiting)
            if not chunk:
                continue
            for msg_type, _node, payload in decoder.feed(chunk):
                if msg_type == MSG_HUB_CAN_FRAMES:
                    _seq, frames = decode_batch(payload)
                    os.write(pty_fd, b"".join(slcan_line(i, d, e) for i, e, d in frames))
                    counts["to_pty_frames"] += len(frames)

    def busy_loop():
        while not stop.is_set():
            t = time.monotonic()
            x = 0
            while time.monotonic() - t < busy * 1e-3:
                x += 1
            time.sleep((1 - busy) * 1e-3)

    threads = [threading.Thread(target=f, daemon=True) for f in (pty_side, hub_side)]
    if busy:
        threads.append(threading.Thread(target=busy_loop, daemon=True))
    cpu0, wall0 = time.process_time(), time.monotonic()
    for th in threads:
        th.start()
    time.sleep(seconds + 0.6)
    cpu = time.process_time() - cpu0
    wall = time.monotonic() - wall0
    stop.set()
    results.put(("bridge", {**counts, "cpu_pct": 100 * cpu / wall}))


def run_client(fd, iface, t0, seconds, results):
    """slcand + piper_sdk: a raw tty client, or a SocketCAN socket on the kernel slcan."""
    lat, got = [], [0]
    stop = threading.Event()
    if iface:
        sock = socket.socket(socket.AF_CAN, socket.SOCK_RAW, socket.CAN_RAW)
        sock.bind((iface,))
        sock.settimeout(0.1)

    def receive(can_id, data):
        now = time.monotonic_ns()
        got[0] += 1
        sent = struct.unpack("<Q", data)[0]
        if sent >= t0 + WARMUP_S * 1e9:
            lat.append(now - sent)

    def reader():
        pending = b""
        while not stop.is_set():
            if iface:
                try:
                    can_id, dlc, data = struct.unpack("=IB3x8s", sock.recv(16))
                except socket.timeout:
                    continue
                receive(can_id, data[:dlc])
                continue
            if not select.select([fd], [], [], 0.1)[0]:
                continue
            lines = (pending + os.read(fd, 65536)).split(b"\r")
            pending = lines.pop()
            for line in lines:
                f = parse_slcan(line)
                if f:
                    receive(f[0], f[2])

    th = threading.Thread(target=reader, daemon=True)
    th.start()
    sent, cycle = 0, 0
    t_start = t0 / 1e9
    while True:
        t = t_start + cycle * CYCLE_S
        if t >= t_start + seconds:
            break
        wait_until(t)
        for can_id in COMMAND_IDS:
            if iface:
                sock.send(struct.pack("=IB3x8s", can_id, 8, stamp()))
            else:
                os.write(fd, slcan_line(can_id, stamp()))
            sent += 1
        cycle += 1
    time.sleep(0.5)
    stop.set()
    th.join()
    results.put(("client", {"sent": sent, "got": got[0], "lat": stats(lat)}))


# --- orchestration ---

def raw_pty():
    master, slave = pty.openpty()
    tty.setraw(slave)
    return master, slave


def link(name, slave):
    os.makedirs(LINK_DIR, exist_ok=True)
    path = os.path.join(LINK_DIR, name)
    if os.path.lexists(path):
        os.remove(path)
    os.symlink(os.ttyname(slave), path)
    return path


def iface_up(iface):
    try:
        with open(f"/sys/class/net/{iface}/flags") as f:
            return int(f.read(), 16) & 1
    except OSError:
        return False


def run_one(path, window_ms, busy, seconds, iface):
    hub_master, hub_slave = raw_pty()
    procs = []
    results = mp.Queue()
    if path == "bridge":
        can_master, can_slave = raw_pty()
        client_fd = can_slave
        client_path = link("can-bridge", can_slave)
    else:
        client_fd = hub_slave
        client_path = link("can-hub", hub_slave)
    if iface:
        print(f"  attach the client: sudo tools/slcan_up.sh {client_path} {iface}  (waiting)", flush=True)

    def start_bridge(total):
        p = mp.Process(target=run_bridge, args=(can_master, os.ttyname(hub_slave), window_ms / 1e3, busy,
                                                total, results))
        p.start()
        procs.append(p)

    if path == "bridge" and iface:
        # Up before slcand attaches, so its C/S8/O get answers; it runs for the whole wait.
        start_bridge(3600)
        while not iface_up(iface):
            time.sleep(0.2)
        time.sleep(1.0)
    elif iface:
        # Direct: a responder on the hub PTY until slcand is attached, then the hub takes over.
        while not iface_up(iface):
            if select.select([hub_master], [], [], 0.2)[0]:
                for line in os.read(hub_master, 4096).split(b"\r")[:-1]:
                    os.write(hub_master, slcan_reply(line))
        time.sleep(1.0)
        while select.select([hub_master], [], [], 0.05)[0]:
            os.read(hub_master, 4096)
    elif path == "bridge":
        start_bridge(seconds + 0.5)
        time.sleep(0.5)

    t0 = time.monotonic_ns() + int(0.3e9)
    for target, args in ((run_hub, (hub_master, path == "direct", t0, seconds, results)),
                         (run_client, (client_fd, iface, t0, seconds, results))):
        p = mp.Process(target=target, args=args)
        p.start()
        procs.append(p)
    out = {}
    want = {"hub", "client"} | ({"bridge"} if path == "bridge" and not iface else set())
    while not want <= out.keys():
        name, res = results.get(timeout=seconds + 30)
        out[name] = res
    for p in procs:
        p.join(timeout=5)
        if p.is_alive():
            p.terminate()
    for fd in (hub_master, hub_slave) + ((can_master, can_slave) if path == "bridge" else ()):
        os.close(fd)
    return out


def fmt(lat):
    if not lat.get("n"):
        return f"{'no samples':>34}"
    return f"{lat['p50']:6.2f} {lat['p90']:6.2f} {lat['p99']:6.2f} {lat['p999']:6.2f} {lat['max']:6.1f}"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--seconds", type=float, default=20)
    ap.add_argument("--path", choices=["direct", "bridge"], help="one run (default: the sweep)")
    ap.add_argument("--window-ms", type=float, default=1.0)
    ap.add_argument("--busy", type=float, default=0.0, help="fraction of each ms a bridge thread computes")
    ap.add_argument("--socketcan", metavar="IFACE", help="client on a SocketCAN interface (needs sudo slcand)")
    args = ap.parse_args()
    if args.path:
        runs = [(args.path, args.window_ms, args.busy)]
    else:
        runs = [("direct", 0, 0), ("bridge", 0, 0), ("bridge", 1, 0), ("bridge", 1, 0.3)]

    print(f"{args.seconds:g} s per run, {WARMUP_S:g} s warm-up not counted; latencies in ms\n")
    print(f"{'path':>6} {'window':>6} {'busy':>4} | {'PC -> hub (commands) p50    p90    p99  p99.9   max':>52} | "
          f"{'hub -> PC (feedback) p50    p90    p99  p99.9   max':>52} | lost c/f  bridge")
    for path, window_ms, busy in runs:
        r = run_one(path, window_ms, busy, args.seconds, args.socketcan)
        h, c, b = r["hub"], r["client"], r.get("bridge")
        lost = f"{c['sent'] - h['got']}/{h['sent'] - c['got']}"
        extra = ""
        if b:
            extra = f"{b['cpu_pct']:4.0f}% CPU, {b['to_hub_frames'] / max(1, b['to_hub_batches']):.1f} frames/batch"
        print(f"{path:>6} {window_ms:>4g}ms {busy:>4g} | {'':>17}{fmt(h['lat'])} | {'':>17}{fmt(c['lat'])} | "
              f"{lost:>8}  {extra}", flush=True)


if __name__ == "__main__":
    main()
