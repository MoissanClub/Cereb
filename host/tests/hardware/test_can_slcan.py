#!/usr/bin/env python3
"""CAN Phase 1, wired CAN over slcan (docs/roadmap.md, CAN bus support): two v2 carriers in wired
CAN mode, each on this PC's USB, talking to each other over CAN. Speaks slcan directly
(slcan_board.py), so no slcand: runs on Linux and macOS.

    PC --USB-- A (wired, CAN) ==CAN-H/CAN-L/GND== B (wired, CAN) --USB-- PC

Set both boards up first on the dashboard: Motor bus CAN, Mode Wired, Save & Reboot. Wiring:
J6 to J6, CAN-H, CAN-L and GND only (not the power pin), JP5 closed on both.

    python3 test_can_slcan.py /dev/ttyACM0 /dev/ttyACM1 [--seconds 10]
    python3 test_can_slcan.py /dev/ttyACM0           # one board: the commands only
    python3 test_can_slcan.py --counters /dev/ttyACM0 # print the counters, change nothing
                                                      # (stop slcand first: it holds the port)

Checks:
  - commands: version, serial number, counters, a bad command and a frame while closed are refused;
  - frames both ways at 1 Mbit/s: standard and extended IDs at their limits, every length 0-8,
    remote frames, byte for byte;
  - every bit rate 100k-1M: 20 frames each way;
  - timestamps (Z1);
  - listen-only: the listener hears the frame, never ACKs it, and refuses to send;
  - load at an AgileX PiPER's rate: A sends 1,000 frames/s (its commands), B 3,000 frames/s (its
    feedback), both at once for --seconds; every frame arrives in order, with the host-to-host
    latency, and no drop counter moves.
"""

import argparse
import statistics
import sys
import threading
import time

from slcan_board import SLCAN_CODE, SlcanBoard

results = []


def check(name, ok, detail=""):
    results.append(ok)
    print(f"{'PASS' if ok else 'FAIL'}  {name}" + (f"  ({detail})" if detail else ""))


def commands(b, label):
    v = b.command("V")
    check(f"{label} version", v.startswith("V") and len(v) == 5, v)
    n = b.command("N")
    check(f"{label} serial number", n.startswith("N") and len(n) == 5, n)
    b.command("C")
    c = b.counters()
    check(f"{label} counters while closed", c["open"] is False, f"bit rate {c['bitrate']}")
    check(f"{label} refuses a bad command", b.command("X") == "\a")
    check(f"{label} refuses a frame while closed", b.command("t1230") == "\a")
    check(f"{label} refuses an unsupported bit rate (S0, 10k)", b.command("S0") == "\a")
    return n


FRAMES = (
    [dict(can_id=i, data=bytes(range(n))) for i, n in ((0x000, 0), (0x123, 1), (0x7FF, 8))]
    + [dict(can_id=0x200 + n, data=bytes([0xA5] * n)) for n in range(9)]
    + [dict(can_id=i, data=b"\x01\x02\x03\x04\x05\x06\x07\x08", extended=True)
       for i in (0x00000000, 0x12345678, 0x1FFFFFFF)]
    + [dict(can_id=0x321, rtr=True, dlc=4), dict(can_id=0x0ABCDEF, extended=True, rtr=True, dlc=8)]
)


def expect(f):
    return (f["can_id"], b"" if f.get("rtr") else f["data"], f.get("extended", False),
            f.get("rtr", False), f.get("dlc", len(f.get("data", b""))))


def exchange(src, dst, frames, timeout=1.0):
    """Sends `frames` from src; returns (what dst received, what was expected), as frame tuples."""
    dst.drain_frames()
    for f in frames:
        src.send(**f)
    want = [expect(f) for f in frames]
    got, deadline = [], time.time() + timeout
    while len(got) < len(want) and time.time() < deadline:
        got += [fr[:5] for _t, fr in dst.drain_frames()]
        time.sleep(0.01)
    return got, want


def frames_both_ways(a, b):
    for src, dst, label in ((a, b, "A -> B"), (b, a, "B -> A")):
        got, want = exchange(src, dst, FRAMES)
        bad = [i for i, (g, w) in enumerate(zip(got, want)) if g != w]
        check(f"{label}: {len(want)} frames (standard, extended, lengths 0-8, remote)",
              got == want, f"{len(got)} received" + (f", first wrong #{bad[0]}: {got[bad[0]]} != {want[bad[0]]}" if bad else ""))


def every_bitrate(a, b):
    for rate in SLCAN_CODE:
        a.open(rate)
        b.open(rate)
        frames = [dict(can_id=0x100 + i, data=bytes([i] * 8)) for i in range(20)]
        ab, want = exchange(a, b, frames)
        ba, _ = exchange(b, a, frames)
        check(f"{rate // 1000}k: 20 frames each way", ab == want and ba == want,
              f"A->B {len(ab)}, B->A {len(ba)}")
    a.open()
    b.open()


def timestamps(a, b):
    a.command("C")
    b.command("C")
    ok = b.command("Z1") == "" and a.command("Z0") == ""
    a.open()
    b.open()
    a.send(0x55, b"\x01")
    t = None
    deadline = time.time() + 1
    while t is None and time.time() < deadline:
        for _t, fr in b.drain_frames():
            t = fr[5]
        time.sleep(0.01)
    check("timestamps on (Z1): a received frame carries 0-59999 ms", ok and t is not None and 0 <= t < 60000, f"{t}")
    b.command("C")
    b.command("Z0")
    b.open()


def listen_only(a, b):
    b.open(listen_only=True)
    check("listen-only refuses to send", b.command("t1231AA") == "\a")
    b.drain_frames()
    a.send(0x7A, b"\x42")
    time.sleep(0.3)
    heard = [fr for _t, fr in b.drain_frames() if fr[0] == 0x7A]
    a_counters = a.counters()
    # No node ACKs, so A resends until it's closed: the listener hears copies.
    check("listen-only hears the frame and doesn't ACK it", len(heard) >= 2 and a_counters["tec"] > 0,
          f"{len(heard)} copies heard, A's TEC {a_counters['tec']}")
    a.command("C")
    a.open()
    b.open()
    got, want = exchange(a, b, [dict(can_id=0x7B, data=b"\x01")])
    check("both back to normal after listen-only", got == want)


def load(a, b, seconds):
    """A at 1,000 frames/s and B at 3,000 frames/s, both at once: PiPER's commands and feedback."""
    plan = [(a, b, "A -> B", 1000, 0x150), (b, a, "B -> A", 3000, 0x2A0)]
    before = {id(x): x.counters() for x in (a, b)}
    for x in (a, b):
        x.drain_frames()
    sent_at = {}

    def sender(src, label, rate, base):
        batch = max(1, rate // 200)  # 200 writes/s, as piper_sdk's 200 Hz cycle
        period, seq, t_next, end = 1 / 200, 0, time.perf_counter(), time.perf_counter() + seconds
        times = sent_at[label] = []
        while time.perf_counter() < end:
            lines = []
            for _ in range(batch):
                lines.append(f"t{base + seq % 8:03X}8{seq:016X}\r")
                seq += 1
            t = time.perf_counter()
            src.write("".join(lines).encode())
            times += [t] * batch
            t_next += period
            time.sleep(max(0, t_next - time.perf_counter()))

    threads = [threading.Thread(target=sender, args=(src, label, rate, base)) for src, _d, label, rate, base in plan]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    time.sleep(0.5)
    for src, dst, label, rate, base in plan:
        sent = sent_at[label]
        got = [(t, int.from_bytes(fr[1], "big")) for t, fr in dst.drain_frames() if base <= fr[0] < base + 8]
        seqs = [s for _t, s in got]
        in_order = seqs == list(range(len(seqs)))
        lat = sorted((t - sent[s]) * 1000 for t, s in got if s < len(sent))
        detail = f"{len(got)} of {len(sent)} at {rate}/s"
        if lat:
            detail += (f"; latency median {statistics.median(lat):.2f} ms, p99 {lat[int(len(lat) * 0.99) - 1]:.2f} ms, "
                       f"max {lat[-1]:.2f} ms")
        check(f"load {label}", len(got) == len(sent) and in_order, detail + ("" if in_order else "; OUT OF ORDER or gaps"))
    for x, label in ((a, "A"), (b, "B")):
        c, c0 = x.counters(), before[id(x)]
        moved = {k: c[k] - c0[k] for k in ("tx_rejected", "tx_failed", "rx_missed", "rx_overrun", "usb_dropped", "bus_off_count")
                 if c[k] != c0[k]}
        check(f"load: {label} drop and error counters unchanged", not moved, str(moved or c))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("ports", nargs="+", help="one or two board device paths")
    ap.add_argument("--seconds", type=float, default=10, help="load test length")
    ap.add_argument("--counters", action="store_true", help="only print each board's counters")
    args = ap.parse_args()
    if args.counters:
        for p in args.ports:
            b = SlcanBoard(p)
            print(p, b.counters())
            b.close(close_channel=False)
        return
    if len(args.ports) > 2:
        sys.exit("one or two ports")

    boards = [SlcanBoard(p) for p in args.ports]
    try:
        serials = [commands(x, f"{lab} ({x.port})") for x, lab in zip(boards, "AB")]
        if len(boards) == 2:
            check("the two boards report different serial numbers", serials[0] != serials[1], " ".join(serials))
            a, b = boards
            a.open()
            b.open()
            frames_both_ways(a, b)
            every_bitrate(a, b)
            timestamps(a, b)
            listen_only(a, b)
            load(a, b, args.seconds)
    finally:
        for x in boards:
            x.close()
    print(f"\n{'ALL PASSED' if all(results) else 'SOME FAILED'} ({results.count(False)} failures)")
    sys.exit(0 if all(results) else 1)


if __name__ == "__main__":
    main()
