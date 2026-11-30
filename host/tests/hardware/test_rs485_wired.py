#!/usr/bin/env python3
"""RS-485 in wired mode, end to end, without a servo (docs/roadmap.md, RS-485 support): the real
dynamixel_sdk on board A's port talks over RS-485 to fake Dynamixel servos
(cereb.tools.fake_dynamixel) on board B's port.

    PC --USB-- A (wired, RS-485) ==A/B/GND== B (wired, RS-485) --USB-- fake servos

Set both boards up first on the dashboard: Motor bus RS-485, Mode Wired, the same baud rate on
both (1,000,000 unless --baud says otherwise), then Save & Reboot. Wiring as for test_rs485.py:
J5 to J5, A to A, B to B, GND to GND, JP4 open on both.

    pip install dynamixel-sdk
    python3 test_rs485_wired.py /dev/ttyACM0 /dev/ttyACM1 [--ids 1 2 3] [--rounds 200]

Checks, each through both boards and both directions of the bus:
  - PING every ID, and a broadcast ping finds them all;
  - WRITE Goal Position, then READ Present Position returns it;
  - SYNC_WRITE and SYNC_READ across every ID (what lerobot and LEAP-style hands use), repeated
    --rounds times, counting failures and the round-trip time.

The fake servos answer after the PC's USB round trip, so the times are not a real servo's; this
checks the protocol, the bus turnaround and the wiring, not the tightest timing.
"""

import argparse
import statistics
import sys
import time

from dynamixel_sdk import COMM_SUCCESS, GroupSyncRead, GroupSyncWrite, PacketHandler, PortHandler

from cereb.tools.fake_dynamixel import ADDR_GOAL_POSITION, ADDR_PRESENT_POSITION, MODEL_XM430_W350, FakeBus

results = []


def check(name, ok, detail=""):
    results.append(ok)
    print(f"{'PASS' if ok else 'FAIL'}  {name}" + (f"  ({detail})" if detail else ""))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("sdk_port", help="board A: dynamixel_sdk's end")
    ap.add_argument("servo_port", help="board B: the fake servos' end")
    ap.add_argument("--ids", type=int, nargs="+", default=[1, 2, 3])
    ap.add_argument("--baud", type=int, default=1000000, help="the boards' saved motor bus baud rate")
    ap.add_argument("--rounds", type=int, default=200)
    args = ap.parse_args()

    fake = FakeBus(args.servo_port, args.ids)
    fake.start()
    port = PortHandler(args.sdk_port)
    if not port.openPort():
        sys.exit(f"cannot open {args.sdk_port}")
    port.setBaudRate(args.baud)  # a native-USB Cereb ignores it; the boards run their saved rate
    ph = PacketHandler(2.0)
    # In case opening the ports reset a board: let it boot back into wired mode -- boot plus the
    # 2 s "config" window takes a C5 about 4 s, so 3 s was too short.
    time.sleep(6)

    for i in args.ids:
        model, comm, err = ph.ping(port, i)
        check(f"ping ID {i}", comm == COMM_SUCCESS and model == MODEL_XM430_W350,
              f"model {model}, {ph.getTxRxResult(comm)}")
    found, comm = ph.broadcastPing(port)
    check("broadcast ping finds every ID", comm == COMM_SUCCESS and sorted(found) == sorted(args.ids),
          f"found {sorted(found)}, {ph.getTxRxResult(comm)}")

    i = args.ids[0]
    comm, err = ph.write4ByteTxRx(port, i, ADDR_GOAL_POSITION, 1234)
    pos, comm2, err = ph.read4ByteTxRx(port, i, ADDR_PRESENT_POSITION)
    check(f"write then read ID {i}", comm == COMM_SUCCESS and comm2 == COMM_SUCCESS and pos == 1234,
          f"read back {pos}, {ph.getTxRxResult(comm2)}")

    sync_write = GroupSyncWrite(port, ph, ADDR_GOAL_POSITION, 4)
    sync_read = GroupSyncRead(port, ph, ADDR_PRESENT_POSITION, 4)
    for i in args.ids:
        sync_read.addParam(i)
    failures, times = 0, []
    for n in range(args.rounds):
        goals = {i: (n * 37 + i * 1000) % 4096 for i in args.ids}
        sync_write.clearParam()
        for i, g in goals.items():
            sync_write.addParam(i, list(g.to_bytes(4, "little")))
        if sync_write.txPacket() != COMM_SUCCESS:
            failures += 1
            continue
        t0 = time.perf_counter()
        comm = sync_read.txRxPacket()
        times.append((time.perf_counter() - t0) * 1000)
        if comm != COMM_SUCCESS or any(sync_read.getData(i, ADDR_PRESENT_POSITION, 4) != g for i, g in goals.items()):
            failures += 1
    detail = f"{failures} failed of {args.rounds}"
    if times:
        detail += f"; sync read {statistics.median(times):.2f} ms median, {max(times):.2f} ms max"
    check(f"sync write + sync read, {len(args.ids)} IDs", failures == 0, detail)

    port.closePort()
    fake.stop.set()
    print(f"\n{'ALL PASSED' if all(results) else 'SOME FAILED'} ({results.count(False)} failures); "
          f"the fake servos took {fake.requests} requests")
    sys.exit(0 if all(results) else 1)


if __name__ == "__main__":
    main()
