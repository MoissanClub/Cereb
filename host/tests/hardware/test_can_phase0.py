#!/usr/bin/env python3
"""CAN phase 0 bring-up on v2 carriers (docs/roadmap.md, CAN bus support): runs the board's CAN
self-test and listen pass over USB serial, the same checks as the dashboard's CAN buttons.

Each board is put into Configuration Mode: this script resets it (RTS, as esptool does; a plain
port open doesn't reset every board), and if it is configured types "config" in the boot window. No settings are changed; Motor bus need not be
set to CAN, since "cantest" and "canlisten" work in Configuration Mode whatever is saved
("cantest" runs at the saved CAN bit rate, 1 Mbit/s unless changed).

One board (JP5 closed, nothing else on J6; unterminated, the bus only works up to 125k):
    python3 test_can_phase0.py /dev/ttyACM0
  - self-test: 8 of 8 frames back through the transceiver.

Two boards (J6 to J6: CAN-H, CAN-L, GND only; JP5 closed on both):
    python3 test_can_phase0.py /dev/ttyACM0 /dev/ttyACM1
  - each board's self-test;
  - A self-tests while B listens, then the other way round: the listener must hear the
    self-test IDs (0x7ff and 0x1ffffff1..7) at 1 Mbit/s, which shows one board receiving
    another's frames.

Ports are device paths; with none given, the two (or one) plugged-in boards are used.
Exits 0 when every check passes.
"""

import argparse
import sys
import threading
import time

from cereb.ports import list_boards
from config_mode_board import Board

SELF_TEST_STD_ID = 0x7FF
SELF_TEST_EXT_IDS = {0x1FFFFFF0 + n for n in range(1, 8, 2)}  # can_check.cpp: odd frames are extended

results = []


def check(name, ok, detail=""):
    results.append(ok)
    print(f"{'PASS' if ok else 'FAIL'}  {name}" + (f"  ({detail})" if detail else ""))


def self_test(board, label):
    r = board.command("cantest")
    s = r.get("stats", {})
    check(f"{label} self-test", r.get("ok", False),
          f"{r.get('received')}/{r.get('sent')} frames back at {r.get('bitrate')} bit/s, "
          f"bus errors {s.get('bus_errors')}, TEC {s.get('tx_error_counter')}" + (f" -- {r['error']}" if "error" in r else ""))


def cross_test(sender, listener, label):
    """listener listens (1 Mbit/s first, for 400 ms) while sender self-tests a few times in that window."""
    reply = {}
    t = threading.Thread(target=lambda: reply.update(listener.command("canlisten")))
    t.start()
    time.sleep(0.08)  # the listener's 1 Mbit/s window has started
    for _ in range(3):
        sender.command("cantest")
        time.sleep(0.05)
    t.join()
    rate = next((r for r in reply.get("rates", []) if r["bitrate"] == 1000000), {})
    heard = {(i["id"], i["extended"]) for i in rate.get("ids", [])}
    got_std = (SELF_TEST_STD_ID, False) in heard
    got_ext = any((i, True) in heard for i in SELF_TEST_EXT_IDS)
    check(f"{label}: listener hears the sender at 1 Mbit/s", got_std and got_ext,
          f"{rate.get('frames', 0)} frames, ids {sorted(hex(i) + ('x' if e else '') for i, e in heard)}, "
          f"detected_bitrate {reply.get('detected_bitrate')}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("ports", nargs="*", help="one or two board device paths (default: the plugged-in boards)")
    args = ap.parse_args()
    ports = args.ports or [dev for dev, _mac, _name in list_boards()]
    if not 1 <= len(ports) <= 2:
        sys.exit(f"need one or two boards, found {len(ports)}: {ports} -- name the ports")

    boards = [Board(p) for p in ports]
    for b in boards:
        print(f"{b.port}: waiting for Configuration Mode...")
        b.enter_config_mode()

    labels = ["A", "B"]
    for b, label in zip(boards, labels):
        self_test(b, f"{label} ({b.port})")
    if len(boards) == 2:
        cross_test(boards[0], boards[1], "A -> B")
        cross_test(boards[1], boards[0], "B -> A")

    print(f"\n{'ALL PASSED' if all(results) else 'SOME FAILED'} ({results.count(False)} failures)")
    sys.exit(0 if all(results) else 1)


if __name__ == "__main__":
    main()
