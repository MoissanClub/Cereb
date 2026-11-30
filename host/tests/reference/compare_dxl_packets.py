#!/usr/bin/env python3
"""Checks Dynamixel Protocol 2.0 packets built by the firmware (firmware/src/motor/dynamixel_packet.cpp:
sync writes of 1, 2 and 4 bytes, goal positions that need byte stuffing, a read) byte-for-byte
against dynamixel_sdk's. The SDK writes into a PTY so its exact on-wire bytes can be captured.

Run with a Python that has dynamixel_sdk, e.g. lerobot's environment (tools/check.sh uses
$DXL_PY, default $LEROBOT_PY):
    /path/to/lerobot/.venv/bin/python compare_dxl_packets.py
"""
import os
import pty
import subprocess
import sys

import dynamixel_sdk as dxl

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, "..", "..", "..")
FW = os.path.join(ROOT, "firmware", "src")
NATIVE = os.path.join(ROOT, "firmware", "test", "native")  # the C++ drivers built below
BIN = os.path.join(ROOT, "firmware", ".pio", "test-bin")  # build output, not in git
os.makedirs(BIN, exist_ok=True)


def firmware_packets():
    exe = os.path.join(BIN, "dxl_packets")
    subprocess.run(["g++", "-std=c++17", "-O2", "-Wall", "-I", os.path.join(FW, "motor"),
                    os.path.join(NATIVE, "dxl_packets.cpp"),
                    os.path.join(FW, "motor", "dynamixel_packet.cpp"), "-o", exe], check=True)
    out = subprocess.run([exe], check=True, capture_output=True, text=True).stdout
    return [bytes.fromhex(line) for line in out.split()]


def sdk_packets(goal_ticks):
    master, slave = pty.openpty()
    port = dxl.PortHandler(os.ttyname(slave))
    port.openPort()
    ph = dxl.PacketHandler(2.0)
    captured = []

    def capture():
        captured.append(os.read(master, 4096))

    def sync_write(addr, length, ids, values):
        g = dxl.GroupSyncWrite(port, ph, addr, length)
        for i, val in zip(ids, values):
            g.addParam(i, list(int(val).to_bytes(length, "little", signed=True)))
        g.txPacket()
        capture()

    all_ids, some = list(range(16)), [0, 4, 8]
    sync_write(64, 1, all_ids, [0] * 16)
    sync_write(11, 1, all_ids, [3] * 16)
    sync_write(64, 1, all_ids, [1] * 16)
    sync_write(84, 2, all_ids, [800] * 16)
    sync_write(84, 2, some, [400] * 3)
    sync_write(80, 2, all_ids, [0] * 16)
    for ticks in goal_ticks:
        sync_write(116, 4, all_ids, ticks)
    ph.readTx(port, 7, 132, 4)
    capture()
    return captured


def main():
    fw = firmware_packets()
    # Goal positions: decoded from the firmware's own packets, so both sides send the same values;
    # this test is about the packet bytes.
    # Layout: header FF FF FD 00, ID, LEN(2), INSTR = 8 bytes; addr(2) + data_len(2); then per
    # motor ID + 4 data bytes starting at byte 12.
    goal_ticks = [[int.from_bytes(p[13 + k * 5:17 + k * 5], "little", signed=True) for k in range(16)]
                  for p in fw[6:10]]
    assert all(p[12 + k * 5] == k for p in fw[6:10] for k in range(16)), "unexpected packet layout"
    sdk = sdk_packets(goal_ticks)
    names = ["torque off", "operating mode", "torque on", "P gain", "P gain, 3 motors",
             "D gain"] + [f"goal positions #{i}" for i in range(4)] + \
            ["read Present_Position"]
    ok = len(fw) == len(sdk)
    for name, a, b in zip(names, fw, sdk):
        same = a == b
        ok &= same
        print(f"{'OK  ' if same else 'DIFF'} {name:22s} {len(a):3d}B" + ("" if same else f"\n  fw  {a.hex(' ')}\n  sdk {b.hex(' ')}"))
    print("PASS" if ok else "FAIL")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
