#!/usr/bin/env python3
"""Experiment: one node in wireless mode + Hub in bridge mode.
Measures:
  - node<->hub round trip (from the node's own serial [status] line, hub_round_trip_us)
  - hub<->PC round trip (framing-layer ping/pong)
  - node<->PC round trip (a real MSG_HUB_RAW_RELAY request/response through the Hub --
    the only PC<->node path that exists in wireless mode)
  - node<->node: not applicable -- wireless mode has pairing disabled by design (that's
    paired mode's job), so there is no node<->node channel to measure here.

Single unified read loop on the Hub's serial port (both ping/pong and raw-relay traffic share
one port and one decoder) -- an earlier version of this script ran two independent blocking
"wait for my specific response" loops on the same port and each one occasionally stole the
other's reply out of the stream, producing silent zero-sample gaps. Not a repeat of a bug
already fixed elsewhere in this project -- a fresh instance of the same general class of
mistake (never assume you're the only reader of a shared stream).
"""
import re
import statistics
import struct
import sys
import time

import serial

from cereb.hub_serial import HOST_SERIAL_BAUD, FRAME_MSG_PC_PONG, FrameDecoder, decode_pc_pong, encode_frame, encode_pc_ping

DURATION_S = float(sys.argv[1]) if len(sys.argv) > 1 else 40.0
NODE_PORT = "/dev/ttyACM2"
HUB_PORT = "/dev/ttyACM1"
WIRELESS_NODE_INDEX = 1  # whichever index the Hub assigned NODE_PORT's board this run --
                         # check the Hub's own "[hub_client] registered with Hub, assigned
                         # index N" log line on that board before running, registration order
                         # (and therefore index) isn't guaranteed to be the same across runs

MSG_HUB_RAW_RELAY = 0x35
FRAME_MSG_PC_PING = 0xE0
NODE_INDEX_NONE = 0xFF
CEREB_PROTOCOL_VERSION = 4  # must match firmware/include/config.h

STATUS_RE = re.compile(r"hub_round_trip_us=(\d+)")


def build_raw_relay_request(payload: bytes) -> bytes:
    # Only header + actual payload -- no padding to the 241-byte max capacity. Firmware and
    # ESP-NOW both already handle variable-length requests/responses correctly; the padding
    # was pure waste that made every relay round trip pay the Hub's USB-Serial-JTAG link's
    # transfer-time cost for the full 250-byte ceiling even for a 6-byte command (root-caused
    # in docs/history/measurements.md §4.2.3).
    data_len = len(payload)
    body = struct.pack("<BBBIBB", MSG_HUB_RAW_RELAY, CEREB_PROTOCOL_VERSION, 0, 0, 0, data_len)
    body += payload
    return body


def main():
    # timeout=0 (non-blocking): read() returns immediately with whatever's available, even
    # zero bytes -- requesting more bytes than have actually arrived with a nonzero timeout is
    # the exact documented pyserial batching bug (docs/history/measurements.md §4.2.3), reproduced
    # once already earlier in this very script before this fix.
    node = serial.Serial(NODE_PORT, HOST_SERIAL_BAUD, timeout=0)
    hub = serial.Serial(HUB_PORT, HOST_SERIAL_BAUD, timeout=0)
    decoder = FrameDecoder()

    node_hub_rtts = []
    pc_hub_rtts = []
    node_pc_rtts = []

    fake_ping = bytes([0xFF, 0xFF, 0x01, 0x02, 0x01, 0xFB])  # Feetech PING, id=1

    pending_ping_t1 = None   # perf_counter_ns of the outstanding PC<->Hub ping, or None
    pending_relay_t1 = None  # perf_counter_ns of the outstanding raw-relay request, or None

    start = time.monotonic()
    next_pc_hub_ping = start
    next_raw_relay = start + 0.25  # offset so the two don't fire in the same tick
    end = start + DURATION_S
    buf = b""

    while time.monotonic() < end:
        now = time.monotonic()

        if now >= next_pc_hub_ping and pending_ping_t1 is None:
            next_pc_hub_ping = now + 1.0
            pending_ping_t1 = time.perf_counter_ns()
            hub.write(encode_frame(FRAME_MSG_PC_PING, NODE_INDEX_NONE,
                                    encode_pc_ping(pending_ping_t1 // 1000)))
            hub.flush()

        if now >= next_raw_relay and pending_relay_t1 is None:
            next_raw_relay = now + 2.0
            pending_relay_t1 = time.perf_counter_ns()
            hub.write(encode_frame(MSG_HUB_RAW_RELAY, WIRELESS_NODE_INDEX,
                                    build_raw_relay_request(fake_ping)))
            hub.flush()

        chunk = hub.read(300)
        if chunk:
            for msg_type, _idx, payload in decoder.feed(chunk):
                if msg_type == FRAME_MSG_PC_PONG and pending_ping_t1 is not None:
                    t4 = time.perf_counter_ns()
                    pong = decode_pc_pong(payload)
                    if pong["pc_t1_us"] == pending_ping_t1 // 1000:
                        pc_hub_rtts.append((t4 - pending_ping_t1) / 1000.0)
                        pending_ping_t1 = None
                elif msg_type == MSG_HUB_RAW_RELAY and pending_relay_t1 is not None:
                    t4 = time.perf_counter_ns()
                    node_pc_rtts.append((t4 - pending_relay_t1) / 1000.0)
                    pending_relay_t1 = None

        # Drop a stale pending request so one lost reply doesn't stall that measurement forever.
        if pending_ping_t1 is not None and (time.perf_counter_ns() - pending_ping_t1) / 1e9 > 0.8:
            pending_ping_t1 = None
        if pending_relay_t1 is not None and (time.perf_counter_ns() - pending_relay_t1) / 1e9 > 0.8:
            pending_relay_t1 = None

        node_chunk = node.read(2048)
        if node_chunk:
            buf += node_chunk
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1)
            m = STATUS_RE.search(line.decode(errors="replace"))
            if m:
                node_hub_rtts.append(int(m.group(1)))

        time.sleep(0.005)

    elapsed = time.monotonic() - start
    print(f"=== Wireless + Bridge experiment, {elapsed:.0f}s ===\n")

    def summarize(label, vals, unit="us"):
        if not vals:
            print(f"{label}: no samples")
            return
        print(f"{label}: n={len(vals)} min={min(vals):.0f}{unit} "
              f"avg={statistics.mean(vals):.0f}{unit} max={max(vals):.0f}{unit}"
              + (f" stdev={statistics.stdev(vals):.0f}{unit}" if len(vals) > 1 else ""))

    summarize("node<->hub round trip (from node's own heartbeat)", node_hub_rtts)
    summarize("hub<->PC round trip", pc_hub_rtts)
    summarize("node<->PC round trip (raw relay through Hub)", node_pc_rtts)
    print("node<->node round trip: N/A -- wireless mode has no pairing/node-to-node channel")


if __name__ == "__main__":
    main()
