#!/usr/bin/env python3
"""Unit test of wireless CAN's PC side, no boards (docs/wireless-can.md): the batch format against
the same golden bytes as firmware/test/native/test_can_batch.cpp, the slcan helpers, and the
bridge's slcan PTY (cereb.wireless_can.CanNodePort) driven against a simulated node.

    PYTHONPATH=host python3 host/tests/unit/test_wireless_can.py
"""
import os
import select
import struct
import sys
import time
import tty
import types

from cereb.hub_serial import (CAN_CTRL_CLOSE, CAN_CTRL_IS_OPEN, CAN_CTRL_OPEN, CAN_CTRL_TIMESTAMPS,
                              CAN_COUNTER_NAMES, CEREB_PROTOCOL_VERSION, MSG_HUB_CAN_CONTROL,
                              MSG_HUB_CAN_FRAMES, decode_can_batch, decode_can_control_reply,
                              encode_can_batch)
from cereb.wireless_can import CanNodePort, format_frame, parse_frame

failures = 0


def expect(cond, what):
    global failures
    print(("ok:   " if cond else "FAIL: ") + what)
    failures += 0 if cond else 1


GOLDEN = bytes([0, 0, 0, 0, 0, 0, 0, 0x02, 0x01, 3, 0x01,
                0x08, 0xA1, 0x02, 0x34, 0x12, 1, 2, 3, 4, 5, 6, 7, 8,
                0x12, 0x78, 0x56, 0x34, 0x12, 0x5F, 0xEA, 0xAA, 0xBB,
                0x24, 0xFF, 0x07, 0x00, 0x00])


def test_batch():
    frames = [(0x2A1, False, False, bytes(range(1, 9)), 0x1234),
              (0x12345678, True, False, b"\xAA\xBB", 59999),
              (0x7FF, False, True, bytes(4), 0)]
    pkt = encode_can_batch(0x0102, frames, timestamps=True)
    expect(pkt[7:] == GOLDEN[7:], "encode matches the firmware's golden bytes (after the header)")
    seq, got = decode_can_batch(GOLDEN)
    expect(seq == 0x0102 and got == frames, "decode the golden bytes")
    many = [(0x251, False, False, bytes(8))] * 21
    expect(len(encode_can_batch(0, many)) <= 250, "21 standard 8-byte frames fit")
    try:
        encode_can_batch(0, many + many[:1])
        expect(False, "22 frames raise")
    except ValueError:
        expect(True, "22 frames raise")
    _, cut = decode_can_batch(GOLDEN[:-3])
    expect(len(cut) == 2, "a record cut off by the end is dropped")


def test_slcan():
    expect(parse_frame(b"t1238DEADBEEF01020304") == (0x123, False, False, bytes.fromhex("DEADBEEF01020304")),
           "parse t")
    expect(parse_frame(b"T123456782ABCD") == (0x12345678, True, False, b"\xAB\xCD"), "parse T")
    expect(parse_frame(b"r7FF4") == (0x7FF, False, True, bytes(4)), "parse r")
    expect(parse_frame(b"t1232AB") is None, "short data: None")
    expect(parse_frame(b"t8000") is None, "standard ID over 0x7FF: None")
    expect(parse_frame(b"t1239") is None, "length 9: None")
    expect(format_frame((0x123, False, False, b"\x01\x02", None)) == b"t12320102\r", "format t")
    expect(format_frame((0x12345678, True, False, b"", 0x1234)) == b"T1234567801234\r", "format T with timestamp")
    expect(format_frame((0x7FF, False, True, bytes(4), None)) == b"r7FF4\r", "format r")


class FakeNode:
    """Stands in for HubLink + Hub + node: answers control requests, and echoes every frame it
    is sent back with ID + 1 (its 'bus'), as the node's batches would bring them."""

    def __init__(self):
        self.handler = None
        self.batches = []
        self.open = False
        self.timestamps = False
        self.seq = 0

    def register_can_handler(self, index, handler):
        self.handler = handler

    def send_frame(self, msg_type, index, payload):
        if msg_type == MSG_HUB_CAN_CONTROL:
            seq, op, flags, bitrate = struct.unpack_from("<BBBI", payload, 7)
            if op == CAN_CTRL_OPEN:
                self.open, self.timestamps, self.bitrate = True, bool(flags & CAN_CTRL_TIMESTAMPS), bitrate
            elif op == CAN_CTRL_CLOSE:
                self.open = False
            reply = struct.pack("<BBBIBBBBBI", MSG_HUB_CAN_CONTROL, CEREB_PROTOCOL_VERSION, 0, 0, seq, op, 1,
                                (CAN_CTRL_IS_OPEN if self.open else 0), 1, bitrate)
            reply += struct.pack(f"<{len(CAN_COUNTER_NAMES)}I", *range(len(CAN_COUNTER_NAMES)))
            self.handler(MSG_HUB_CAN_CONTROL, reply)
        elif msg_type == MSG_HUB_CAN_FRAMES:
            seq, frames = decode_can_batch(payload)
            self.batches.append(frames)
            echo = [(i + 1, e, r, d, 77 if self.timestamps else None) for i, e, r, d, _ in frames]
            self.handler(MSG_HUB_CAN_FRAMES, encode_can_batch(self.seq, echo, self.timestamps))
            self.seq += 1


def read_until(fd, n_cr, timeout=2.0):
    out, end = b"", time.monotonic() + timeout
    while out.count(b"\r") + out.count(b"\a") < n_cr and time.monotonic() < end:
        if select.select([fd], [], [], 0.05)[0]:
            out += os.read(fd, 65536)
    return out


def test_port():
    node = FakeNode()
    port = CanNodePort(node, {"node_index": 0, "mac": "38:44:BE:BF:BB:A8"}, types.SimpleNamespace(link_dir=""))
    fd = os.open(port.slave_name, os.O_RDWR | os.O_NOCTTY)
    tty.setraw(fd)
    try:
        os.write(fd, b"t1230\r")
        expect(read_until(fd, 1) == b"\a", "a frame before O is refused (BEL)")
        os.write(fd, b"\r\rC\rS8\rZ1\rO\r")
        expect(read_until(fd, 4) == b"\r\r\r\r", "C, S8, Z1, O answered OK")
        expect(node.open and node.timestamps and node.bitrate == 1000000, "the node opened at 1M with timestamps")
        os.write(fd, b"S6\r")
        expect(read_until(fd, 1) == b"\a", "S while open is refused")
        cycle = b"".join(b"t%03X8%016X\r" % (0x151 + i, i) for i in range(5))
        os.write(fd, cycle)
        out = read_until(fd, 10)
        expect(len(node.batches) == 1 and len(node.batches[0]) == 5, "five frames written together go as one batch")
        expect(out.count(b"z\r") == 5, "each frame answered z")
        echoed = [l for l in out.split(b"\r") if l.startswith(b"t")]
        expect(echoed == [b"t%03X8%016X004D" % (0x152 + i, i) for i in range(5)],
               "the node's frames come back in slcan, with timestamps, in order")
        os.write(fd, b"?\r")
        out = read_until(fd, 1)
        expect(out.startswith(b"?{") and b'"tx_failed":2' in out and b'"frames_to_node":5' in out,
               "? merges the node's and the bridge's counters")
        os.write(fd, b"V\rN\r")
        expect(read_until(fd, 2) == b"V0101\rNBBA8\r", "V and N")
        os.write(fd, b"C\r")
        expect(read_until(fd, 1) == b"\r" and not node.open, "C closes the node's channel")
        os.write(fd, b"".join(b"t%03X0\r" % i for i in range(30)))
        expect(read_until(fd, 30).count(b"\a") == 30 and len(node.batches) == 1, "frames after C are refused")
    finally:
        os.close(fd)
        port.close()


def test_linger():
    """Frames written one by one, as kernel slcan writes them, still go as one batch."""
    node = FakeNode()
    port = CanNodePort(node, {"node_index": 0, "mac": "38:44:BE:BF:BB:A8"},
                       types.SimpleNamespace(link_dir="", can_linger_ms=0.3))
    fd = os.open(port.slave_name, os.O_RDWR | os.O_NOCTTY)
    tty.setraw(fd)
    try:
        os.write(fd, b"O\r")
        read_until(fd, 1)
        for i in range(5):
            os.write(fd, b"t%03X0\r" % (0x151 + i))
            time.sleep(0.0001)
        read_until(fd, 10)
        expect([len(b) for b in node.batches] == [5], "five frames 0.1 ms apart: one batch")
        node.batches.clear()
        for i in range(3):
            os.write(fd, b"t%03X0\r" % (0x151 + i))
            time.sleep(0.005)
        read_until(fd, 6)
        expect([len(b) for b in node.batches] == [1, 1, 1], "frames 5 ms apart: a batch each")
        node.batches.clear()
        port.linger_s = 0.005
        t0 = time.monotonic()
        for i in range(8):
            os.write(fd, b"t%03X0\r" % (0x151 + i))
            time.sleep(0.0003)
        read_until(fd, 16)
        expect(len(node.batches) >= 2 and len(node.batches[0]) < 8,
               f"a long linger still sends 1 ms after the first frame ({[len(b) for b in node.batches]})")
    finally:
        os.close(fd)
        port.close()


def test_pty_not_read():
    """Nobody reads the PTY: the node's frames are dropped and counted, never blocking."""
    node = FakeNode()
    port = CanNodePort(node, {"node_index": 0, "mac": "38:44:BE:BF:BB:A8"}, types.SimpleNamespace(link_dir=""))
    port.is_open = True
    t0 = time.monotonic()
    for seq in range(2000):
        frames = [(0x2A1, False, False, bytes(8), None)] * 20
        port.on_hub(MSG_HUB_CAN_FRAMES, encode_can_batch(seq, frames))
    expect(time.monotonic() - t0 < 2.0 and port.counts["pty_dropped"] > 0,
           f"an unread PTY drops frames without blocking ({port.counts['pty_dropped']} dropped)")
    port.on_hub(MSG_HUB_CAN_FRAMES, encode_can_batch(1990, frames))
    expect(port.counts["stale_from_node"] == 1, "an older batch is dropped as stale")
    port.on_hub(MSG_HUB_CAN_FRAMES, encode_can_batch(2005, frames))
    expect(port.counts["gaps_from_node"] == 5, "a gap in the node's sequence is counted")
    port.close()


if __name__ == "__main__":
    test_batch()
    test_slcan()
    test_port()
    test_linger()
    test_pty_not_read()
    print(f"\n{'ALL PASSED' if failures == 0 else 'SOME FAILED'} ({failures} failures)")
    sys.exit(1 if failures else 0)
