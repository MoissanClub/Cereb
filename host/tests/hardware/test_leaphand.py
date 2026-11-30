#!/usr/bin/env python3
"""Quick manual test for LeapHand wired-mode communication over Cereb (Dynamixel Protocol 2.0,
docs/boards.md §2.3/6.5). Pings a sweep of servo IDs and reads Present_Position for
whichever respond, through the ESP32's wired-mode USB<->motor-bus passthrough, using the real
dynamixel_sdk -- the same library lerobot itself uses for XL330/XC330 motors.

Usage:
    python3 test_leaphand.py [port] [--ids 0-15] [--loop N] [--delay SECONDS]

Examples:
    python3 test_leaphand.py                        # /dev/ttyACM0, IDs 0-15, single pass
    python3 test_leaphand.py /dev/ttyACM0 --ids 1-16 # explicit ID range
"""
import argparse
import sys
import time

import dynamixel_sdk as dxl  # noqa: E402

ADDR_PRESENT_POSITION = 132
LEN_PRESENT_POSITION = 4
PROTOCOL_VERSION = 2.0


def parse_id_range(s):
    lo, hi = s.split("-")
    return list(range(int(lo), int(hi) + 1))


def run_once(port, ph, servo_ids):
    alive = []
    for sid in servo_ids:
        model_number, result, error = ph.ping(port, sid)
        if result == dxl.COMM_SUCCESS:
            pos, result2, error2 = ph.read4ByteTxRx(port, sid, ADDR_PRESENT_POSITION)
            if result2 == dxl.COMM_SUCCESS:
                print(f"  ID {sid}: OK (model_number={model_number}, position={pos})")
            else:
                print(f"  ID {sid}: ping OK (model_number={model_number}) but position read "
                      f"FAILED ({ph.getTxRxResult(result2)})")
            alive.append(sid)
    return alive


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("port", nargs="?", default="/dev/ttyACM0")
    parser.add_argument("--ids", default="0-15", help="ID range to scan, e.g. 0-15 or 1-16 (default: 0-15)")
    parser.add_argument("--loop", type=int, default=1)
    parser.add_argument("--delay", type=float, default=0.3)
    args = parser.parse_args()

    servo_ids = parse_id_range(args.ids)

    port = dxl.PortHandler(args.port)
    if not port.openPort():
        print(f"FAILED to open port {args.port}")
        sys.exit(1)
    if not port.setBaudRate(4_000_000):
        print("FAILED to set baud rate")
        sys.exit(1)
    ph = dxl.PacketHandler(PROTOCOL_VERSION)

    print(f"Scanning IDs {servo_ids[0]}-{servo_ids[-1]} on {args.port} ({args.loop} pass(es))...\n")
    for i in range(args.loop):
        print(f"pass {i}:")
        alive = run_once(port, ph, servo_ids)
        if not alive:
            print("  no servos responded")
        if i < args.loop - 1:
            time.sleep(args.delay)

    port.closePort()


if __name__ == "__main__":
    main()
