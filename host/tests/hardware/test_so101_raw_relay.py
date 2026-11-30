#!/usr/bin/env python3
"""Validate Project Cereb's wireless-mode raw-relay path (MSG_HUB_RAW_RELAY) against REAL
SO-101 motor-bus traffic, not synthetic filler bytes.

Byte-exact SO-101 sync_write/sync_read packets are generated with the actual feetech-servo-sdk
(scservo_sdk) that lerobot itself uses -- captured via a PTY loopback so the SDK's real
PortHandler/GroupSyncWrite/GroupSyncRead code runs unmodified, writing to one end of the PTY
while this script reads the bytes from the other end. This is prep for Phase 2 (real SO-101
hardware): it answers whether real multi-servo commands fit the raw-relay's 241-byte
unfragmented ceiling (docs/architecture.md §6.5) -- see the research this test is based on,
which computed sync_write(Goal_Position, 6 servos)=26B, sync_read request=14B, and even a
6-servo Position+Velocity+Load sync_read reply=72B, all comfortably under the cap.

This exercises ONLY the wireless-mode path (PC->Hub->Node->Hub->PC raw relay) -- NOT wired
mode, which has no framing/size cap at all (pure byte passthrough) and needs a different test
(a physical TX/RX loopback jumper on an idle board, since it's hardware-timing-dependent, not
size-dependent).

Usage: python3 test_so101_raw_relay.py [duration_s]
Requires: a Hub (bridge mode) + at least one node (wireless mode), already registered -- see
docs/architecture.md §6.5 / README.md's Configuration AP Mode instructions.
"""
import os
import pty
import struct
import sys
import time

import serial  # noqa: E402
from scservo_sdk import COMM_SUCCESS, GroupSyncRead, GroupSyncWrite, PacketHandler, PortHandler  # noqa: E402

from cereb.hub_serial import HOST_SERIAL_BAUD, FrameDecoder, encode_frame  # noqa: E402

HUB_PORT = "/dev/ttyACM1"
WIRELESS_NODE_INDEX = 0  # check the node's own "[hub_client] registered ... index N" log line

MSG_HUB_RAW_RELAY = 0x35
CEREB_PROTOCOL_VERSION = 4  # must match firmware/include/config.h
MAX_RAW_RELAY_PAYLOAD = 241

# SO-101 (STS3215, protocol 0) control table addresses -- lerobot's src/lerobot/motors/feetech/tables.py
ADDR_GOAL_POSITION = 42
LEN_GOAL_POSITION = 2
ADDR_GOAL_POSITION_TIME_VELOCITY = 42  # Position(42)+Time(44)+Velocity(46), contiguous, 6B/servo
LEN_GOAL_POSITION_TIME_VELOCITY = 6
ADDR_PRESENT_POSITION = 56
LEN_PRESENT_POSITION = 2

SO101_SERVO_IDS = [1, 2, 3, 4, 5, 6]  # shoulder_pan/lift, elbow_flex, wrist_flex/roll, gripper


def capture_sdk_bytes(build_fn) -> bytes:
    """Run `build_fn(port_handler, packet_handler)` against a real scservo_sdk PortHandler
    backed by a PTY, and return exactly the bytes the SDK wrote to the wire."""
    master_fd, slave_fd = pty.openpty()
    slave_name = os.ttyname(slave_fd)

    port = PortHandler(slave_name)
    assert port.openPort(), "failed to open PTY slave as a PortHandler"
    port.setBaudRate(1_000_000)
    packet_handler = PacketHandler(0)  # protocol 0 (STS/SMS series, matches SO-101's STS3215)

    build_fn(port, packet_handler)

    time.sleep(0.05)  # let the write land in the PTY's kernel buffer
    os.set_blocking(master_fd, False)
    captured = b""
    try:
        while True:
            chunk = os.read(master_fd, 4096)
            if not chunk:
                break
            captured += chunk
    except BlockingIOError:
        pass
    port.closePort()
    os.close(master_fd)
    return captured


def build_sync_write_goal_position(port, ph):
    gsw = GroupSyncWrite(port, ph, ADDR_GOAL_POSITION, LEN_GOAL_POSITION)
    for servo_id in SO101_SERVO_IDS:
        gsw.addParam(servo_id, [0x00, 0x08])  # goal position 2048 (mid-range), little-endian
    gsw.txPacket()


def build_sync_write_position_time_velocity(port, ph):
    gsw = GroupSyncWrite(port, ph, ADDR_GOAL_POSITION_TIME_VELOCITY, LEN_GOAL_POSITION_TIME_VELOCITY)
    for servo_id in SO101_SERVO_IDS:
        # position=2048, time=0, velocity=200 -- representative of a real teleoperation move command
        gsw.addParam(servo_id, [0x00, 0x08, 0x00, 0x00, 0xC8, 0x00])
    gsw.txPacket()


def build_sync_read_present_position(port, ph):
    gsr = GroupSyncRead(port, ph, ADDR_PRESENT_POSITION, LEN_PRESENT_POSITION)
    for servo_id in SO101_SERVO_IDS:
        gsr.addParam(servo_id)
    gsr.txPacket()


def build_raw_relay_request(payload: bytes) -> bytes:
    data_len = len(payload)
    assert data_len <= MAX_RAW_RELAY_PAYLOAD, f"{data_len}B exceeds the {MAX_RAW_RELAY_PAYLOAD}B cap"
    body = struct.pack("<BBBIBB", MSG_HUB_RAW_RELAY, CEREB_PROTOCOL_VERSION, 0, 0, 0, data_len)
    body += payload
    return body


def send_and_wait(hub, decoder, payload, timeout_s=1.0):
    frame = encode_frame(MSG_HUB_RAW_RELAY, WIRELESS_NODE_INDEX, build_raw_relay_request(payload))
    t1 = time.perf_counter()
    hub.write(frame)
    hub.flush()
    deadline = time.perf_counter() + timeout_s
    while time.perf_counter() < deadline:
        chunk = hub.read(4096)
        if chunk:
            for msg_type, _idx, resp_payload in decoder.feed(chunk):
                if msg_type == MSG_HUB_RAW_RELAY:
                    rtt_ms = (time.perf_counter() - t1) * 1000
                    ok, data_len = resp_payload[7], resp_payload[8]
                    return ok, data_len, rtt_ms
    return None, None, None


def main():
    print("=== Generating real SO-101 SDK byte sequences (scservo_sdk via PTY capture) ===\n")
    sync_write = capture_sdk_bytes(build_sync_write_goal_position)
    sync_write_ptv = capture_sdk_bytes(build_sync_write_position_time_velocity)
    sync_read = capture_sdk_bytes(build_sync_read_present_position)

    cases = [
        ("sync_write(Goal_Position)", sync_write),
        ("sync_write(Position+Time+Velocity)", sync_write_ptv),
        ("sync_read(Present_Position) request", sync_read),
    ]
    for label, payload in cases:
        print(f"{label}: {len(payload)} bytes")
        print(f"  hex: {payload.hex(' ')}")
        margin = MAX_RAW_RELAY_PAYLOAD - len(payload)
        print(f"  -> {margin}B of headroom under the {MAX_RAW_RELAY_PAYLOAD}B raw-relay cap "
              f"({'OK' if margin >= 0 else 'EXCEEDS CAP'})")

    print("\n=== Feeding real SO-101 traffic through the wireless raw-relay path ===\n")
    hub = serial.Serial(HUB_PORT, HOST_SERIAL_BAUD, timeout=0)
    decoder = FrameDecoder()

    for label, payload in cases:
        ok, data_len, rtt_ms = send_and_wait(hub, decoder, payload)
        if ok is None:
            print(f"{label}: TIMEOUT -- no response")
            continue
        status = "RELAY_OK" if ok == 0 else f"ERR({ok})"
        print(f"{label}: request={len(payload)}B -> {status}, response.data_len={data_len}, "
              f"rtt={rtt_ms:.1f}ms")


if __name__ == "__main__":
    main()
