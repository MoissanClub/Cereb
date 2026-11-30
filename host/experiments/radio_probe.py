#!/usr/bin/env python3
"""Drive the radio probe (firmware/experiments/radio_probe) on two boards: ESP-NOW throughput, loss
and round trip, both directions at once, over a sweep of band, rate and traffic shape. For sizing
wireless CAN (docs/roadmap.md, CAN Phase 2).

    PYTHONPATH=host python3 host/experiments/radio_probe.py HUB_PORT NODE_PORT [--seconds 5]

Traffic shapes, as PiPER's 1,000 command and 3,040 feedback frames/s would travel (a CAN frame
is about 12 bytes in binary):
  - 5ms:  one packet per 5 ms cycle each way: node 200/s x 200 B, hub 200/s x 72 B;
  - 1ms:  1 ms batches: node 1,000/s x 48 B, hub 1,000/s x 24 B;
  - cap-N: capacity, node N/s x 250 B, hub 200/s x 72 B.
The hub pings the node 100 times a second throughout; the round trip includes a full queue.
"""

import argparse
import json
import threading
import time

import serial

SHAPES = {
    "5ms": (200, 200, 200, 72),
    "1ms": (1000, 48, 1000, 24),
    "cap-1000": (1000, 250, 200, 72),
    "cap-2000": (2000, 250, 200, 72),
    "cap-4000": (4000, 250, 200, 72),
}
CONFIGS = [(2, 1, "1M"), (2, 1, "6M"), (2, 1, "12M"), (2, 1, "24M"),
           (5, 36, "6M"), (5, 36, "12M"), (5, 36, "24M")]


class Probe:
    def __init__(self, port):
        self.ser = serial.Serial()
        self.ser.port = port
        self.ser.timeout = 0.1
        self.ser.open()  # DTR/RTS left high: no reset
        time.sleep(0.2)
        self.ser.reset_input_buffer()

    def cmd(self, line, timeout=3.0):
        self.ser.write((line + "\n").encode())
        return self.result(timeout)

    def result(self, timeout):
        end, buf = time.monotonic() + timeout, b""
        while time.monotonic() < end:
            buf += self.ser.read(4096)
            for raw in buf.split(b"\n"):
                if raw.startswith(b"R ") and raw.rstrip().endswith(b"}"):
                    return json.loads(raw[2:])
        raise RuntimeError(f"{self.ser.port}: no reply ({buf[-200:]!r})")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("hub")
    ap.add_argument("node")
    ap.add_argument("--seconds", type=float, default=5)
    ap.add_argument("--shapes", nargs="*", default=list(SHAPES))
    ap.add_argument("--configs", nargs="*", help="band:channel:rate, e.g. 2:1:6M 5:36:6M")
    ap.add_argument("--json", help="also write every result here")
    args = ap.parse_args()
    configs = [(int(b), int(c), r) for b, c, r in (x.split(":") for x in args.configs)] if args.configs else CONFIGS

    hub, node = Probe(args.hub), Probe(args.node)
    hub_mac, node_mac = hub.cmd("mac")["mac"], node.cmd("mac")["mac"]
    ms = int(args.seconds * 1000)
    rows = []
    print(f"hub {hub_mac}, node {node_mac}, {args.seconds:g} s per run\n")
    print(f"{'band':>4} {'ch':>3} {'rate':>4} {'shape':>8} | {'node->hub':>21} | {'hub->node':>21} | "
          f"{'ping rtt ms p50/p99/max':>24} {'pings':>6}")
    for band, ch, rate in configs:
        for p, mac in ((hub, node_mac), (node, hub_mac)):
            r = p.cmd(f"cfg {band} {ch} {rate}")
            if not r.get("ok"):
                raise RuntimeError(f"cfg {band} {ch} {rate}: {r}")
            p.cmd(f"peer {mac}")
        # A band or channel change takes about a second to settle (lost packets, 0.5 s round
        # trips): a warm-up run that isn't counted.
        ts = [threading.Thread(target=p.cmd, args=(f"run {role} 200 72 100 1500", 7)) for p, role in ((hub, "hub"), (node, "node"))]
        for t in ts:
            t.start()
        for t in ts:
            t.join()
        for shape in args.shapes:
            n_pps, n_bytes, h_pps, h_bytes = SHAPES[shape]
            res = {}

            def run(p, key, line):
                res[key] = p.cmd(line, timeout=args.seconds + 5)

            ts = [threading.Thread(target=run, args=(hub, "hub", f"run hub {h_pps} {h_bytes} 100 {ms}")),
                  threading.Thread(target=run, args=(node, "node", f"run node {n_pps} {n_bytes} 0 {ms}"))]
            for t in ts:
                t.start()
            for t in ts:
                t.join()
            h, n = res["hub"], res["node"]
            up = f"{h['rx_stream']}/{n['sent']} ({100 * h['rx_stream'] / max(1, n['sent']):5.1f}%)"
            down = f"{n['rx_stream']}/{h['sent']} ({100 * n['rx_stream'] / max(1, h['sent']):5.1f}%)"
            rtt = h["rtt_us"]
            rtt_s = f"{rtt['p50'] / 1000:.2f}/{rtt['p99'] / 1000:.2f}/{rtt['max'] / 1000:.1f}"
            print(f"{band:>4} {ch:>3} {rate:>4} {shape:>8} | {up:>21} | {down:>21} | {rtt_s:>24} "
                  f"{rtt['n']:>3}/{h['pings']}"
                  + (f"  nomem n{n['nomem']}/h{h['nomem']}" if n["nomem"] or h["nomem"] else "")
                  + (f"  late n{n['late']}" if n["late"] else ""))
            rows.append({"band": band, "channel": ch, "rate": rate, "shape": shape, "hub": h, "node": n})
    if args.json:
        with open(args.json, "w") as f:
            json.dump(rows, f, indent=1)


if __name__ == "__main__":
    main()
