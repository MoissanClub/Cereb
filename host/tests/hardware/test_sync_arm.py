#!/usr/bin/env python3
"""Multi-servo sync-write/sync-read test for the full SO-101 arm over wired-mode passthrough
(docs/boards.md §2.3/6.5). Validates that the ESP32's USB<->motor-bus relay survives a
real GroupSyncRead/GroupSyncWrite -- a single instruction packet addressing all 6 servos at
once -- not just the single-servo ping/read test_wired_motor.py already covers.

Safety: the sync-write test writes each servo's own just-read Present_Position back as its
Goal_Position, so it causes no intended movement. Note that STS servos turn their torque ON when
they receive a Goal_Position write (seen on the bench), so after this test every servo holds its
position with torque enabled. Write Torque_Enable (address 40) = 0 afterwards if the arm should
be back-drivable, e.g. a leader arm.

Usage:
    python3 test_sync_arm.py [port] [id1 id2 ... id6]

Examples:
    python3 test_sync_arm.py                          # /dev/ttyACM0, IDs 1-6
    python3 test_sync_arm.py /dev/ttyACM0 1 2 3 4 5 6  # explicit IDs
"""
import sys

from scservo_sdk import COMM_SUCCESS, GroupSyncRead, GroupSyncWrite, PacketHandler, PortHandler  # noqa: E402

ADDR_PRESENT_POSITION = 56
ADDR_GOAL_POSITION = 42
LEN_POSITION = 2


def main():
    args = sys.argv[1:]
    port_name = args[0] if args and not args[0].isdigit() else "/dev/ttyACM0"
    id_args = args[1:] if args and not args[0].isdigit() else args
    servo_ids = [int(a) for a in id_args] if id_args else [1, 2, 3, 4, 5, 6]

    port = PortHandler(port_name)
    if not port.openPort():
        print(f"FAILED to open port {port_name}")
        sys.exit(1)
    port.setBaudRate(1_000_000)
    ph = PacketHandler(0)  # protocol 0 -- STS/SMS series (SO-101's STS3215)

    print(f"=== Step 1: ping each of {servo_ids} individually ===")
    alive = []
    for sid in servo_ids:
        model_number, result, error = ph.ping(port, sid)
        if result == COMM_SUCCESS:
            print(f"  ID {sid}: OK (model_number={model_number}, error={error})")
            alive.append(sid)
        else:
            print(f"  ID {sid}: FAILED ({ph.getTxRxResult(result)})")
    if not alive:
        print("\nNo servos responded to ping -- aborting sync tests.")
        port.closePort()
        sys.exit(1)

    print(f"\n=== Step 2: GroupSyncRead Present_Position for {alive} ===")
    gsr = GroupSyncRead(port, ph, ADDR_PRESENT_POSITION, LEN_POSITION)
    for sid in alive:
        gsr.addParam(sid)
    result = gsr.txRxPacket()
    if result != COMM_SUCCESS:
        print(f"  GroupSyncRead FAILED: {ph.getTxRxResult(result)}")
        port.closePort()
        sys.exit(1)
    positions = {}
    for sid in alive:
        data = gsr.getData(sid, ADDR_PRESENT_POSITION, LEN_POSITION)
        positions[sid] = data
        print(f"  ID {sid}: position={data}")

    print(f"\n=== Step 3: GroupSyncWrite Goal_Position = each servo's own current position ===")
    gsw = GroupSyncWrite(port, ph, ADDR_GOAL_POSITION, LEN_POSITION)
    for sid in alive:
        pos = positions[sid]
        gsw.addParam(sid, [pos & 0xFF, (pos >> 8) & 0xFF])
    result = gsw.txPacket()
    if result != COMM_SUCCESS:
        print(f"  GroupSyncWrite FAILED: {ph.getTxRxResult(result)}")
        port.closePort()
        sys.exit(1)
    print(f"  GroupSyncWrite sent OK ({len(alive)} servos in one packet)")

    print(f"\n=== Step 4: read back Goal_Position to verify the sync-write landed correctly ===")
    ok_count = 0
    for sid in alive:
        data, result, error = ph.readTxRx(port, sid, ADDR_GOAL_POSITION, LEN_POSITION)
        if result != COMM_SUCCESS:
            print(f"  ID {sid}: readback FAILED ({ph.getTxRxResult(result)})")
            continue
        goal = data[0] | (data[1] << 8)
        match = "OK" if goal == positions[sid] else "MISMATCH"
        if match == "OK":
            ok_count += 1
        print(f"  ID {sid}: wrote {positions[sid]}, read back {goal} -- {match}")

    print(f"\nResult: {ok_count}/{len(alive)} servos verified correctly written via sync-write")
    port.closePort()


if __name__ == "__main__":
    main()
