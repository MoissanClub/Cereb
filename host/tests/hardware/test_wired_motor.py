#!/usr/bin/env python3
"""Quick manual test for wired-mode motor-bus communication (docs/boards.md §2.3/6.5).

Pings a servo and reads its present position through the ESP32's wired-mode USB<->motor-bus
passthrough, using the real feetech-servo-sdk (scservo_sdk) -- the same library lerobot itself
uses. Run repeatedly while checking/adjusting hardware (logic analyzer probes, connections,
etc.) without needing anything beyond a working Python environment with pyserial and
scservo_sdk installed.

Usage:
    python3 test_wired_motor.py [port] [servo_id] [--loop N] [--delay SECONDS]

Examples:
    python3 test_wired_motor.py                      # /dev/ttyACM0, ID 6, single test
    python3 test_wired_motor.py /dev/ttyACM1 6        # explicit port and ID
    python3 test_wired_motor.py /dev/ttyACM0 6 --loop 10 --delay 0.5   # repeat 10x, 0.5s apart
"""
import argparse
import sys
import time

from scservo_sdk import PacketHandler, PortHandler  # noqa: E402

ADDR_PRESENT_POSITION = 56
LEN_PRESENT_POSITION = 2


def run_once(port, ph, servo_id):
    model_number, result, error = ph.ping(port, servo_id)
    if result != 0:
        print(f"  ping FAILED: result={result} ({ph.getTxRxResult(result)})")
        return False
    print(f"  ping OK: model_number={model_number}, error={error}")

    data, result, error = ph.readTxRx(port, servo_id, ADDR_PRESENT_POSITION, LEN_PRESENT_POSITION)
    if result != 0:
        print(f"  position read FAILED: result={result} ({ph.getTxRxResult(result)})")
        return False
    position = data[0] | (data[1] << 8)
    print(f"  position: {position}")
    return True


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("port", nargs="?", default="/dev/ttyACM0", help="Serial port (default: /dev/ttyACM0)")
    parser.add_argument("servo_id", nargs="?", type=int, default=6, help="Servo ID to test (default: 6)")
    parser.add_argument("--loop", type=int, default=1, help="Number of times to repeat the test (default: 1)")
    parser.add_argument("--delay", type=float, default=0.3, help="Seconds between attempts (default: 0.3)")
    args = parser.parse_args()

    port = PortHandler(args.port)
    if not port.openPort():
        print(f"FAILED to open port {args.port}")
        sys.exit(1)
    port.setBaudRate(1_000_000)
    ph = PacketHandler(0)  # protocol 0 -- STS/SMS series (matches SO-101's STS3215)

    print(f"Testing servo ID {args.servo_id} on {args.port} ({args.loop} attempt(s))...\n")
    ok_count = 0
    for i in range(args.loop):
        print(f"attempt {i}:")
        if run_once(port, ph, args.servo_id):
            ok_count += 1
        if i < args.loop - 1:
            time.sleep(args.delay)

    print(f"\nResult: {ok_count}/{args.loop} OK")
    port.closePort()


if __name__ == "__main__":
    main()
