#!/usr/bin/env python3
"""RS-485 bring-up on v2 carriers (docs/roadmap.md, RS-485 support): runs the board's RS-485
self-test and listen window over USB serial, the same checks as the dashboard's RS-485 button.

Each board is put into Configuration Mode (see config_mode_board.py). No settings are changed:
"rs485test" and "rs485listen" use RS-485 while they run whatever motor bus is saved.

One board (nothing on J5):
    python3 test_rs485.py /dev/ttyACM0
  - self-test at 57,600 to 4,000,000 baud: every pattern comes back through the SP3485.

Two boards (J5 to J5: A to A, B to B, GND to GND, not the power pin; JP4 open on both for a
short bench cable):
    python3 test_rs485.py /dev/ttyACM0 /dev/ttyACM1
  - each board's self-test;
  - at each baud rate, A self-tests while B listens, then the other way round: the listener
    must hear the sender's whole test patterns, which shows one board receiving another's bytes.

Ports are device paths; with none given, the two (or one) plugged-in boards are used.
Exits 0 when every check passes.
"""

import argparse
import sys
import threading
import time

from cereb.ports import list_boards
from config_mode_board import Board

BAUDS = [57600, 115200, 1000000, 2000000, 3000000, 4000000]  # rs485_check.cpp's self-test rates
PATTERNS_PER_TEST = 4  # rs485_check.cpp: kRounds

results = []


def check(name, ok, detail=""):
    results.append(ok)
    print(f"{'PASS' if ok else 'FAIL'}  {name}" + (f"  ({detail})" if detail else ""))


def self_test(board, label):
    r = board.command("rs485test")
    rates = ", ".join(f"{x['baud']}: {x['received']}/{x['sent']}" + (f" ({x['mismatched']} changed)" if x["mismatched"] else "")
                      for x in r.get("rates", []))
    check(f"{label} self-test", r.get("ok", False), rates + (f" -- {r['error']}" if "error" in r else ""))


def cross_test(sender, listener, label, baud):
    """listener listens for 600 ms at `baud` while sender self-tests at that rate in the window."""
    reply = {}
    t = threading.Thread(target=lambda: reply.update(listener.command(f"rs485listen {baud} 600")))
    t.start()
    time.sleep(0.2)  # the listener's window has started
    sender.command(f"rs485test {baud}")
    t.join()
    heard = reply.get("patterns", 0)
    check(f"{label} at {baud}: listener hears the sender's patterns", heard == PATTERNS_PER_TEST,
          f"{heard} of {PATTERNS_PER_TEST} patterns, {reply.get('bytes', 0)} bytes, first: {reply.get('first', '')}")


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
        for baud in BAUDS:
            cross_test(boards[0], boards[1], "A -> B", baud)
            cross_test(boards[1], boards[0], "B -> A", baud)

    print(f"\n{'ALL PASSED' if all(results) else 'SOME FAILED'} ({results.count(False)} failures)")
    sys.exit(0 if all(results) else 1)


if __name__ == "__main__":
    main()
