#!/usr/bin/env python3
"""A fake Dynamixel X-series servo (Protocol 2.0) on a serial port, for testing Cereb's motor
bus without a servo (docs/roadmap.md, RS-485 support).

Put it on the far end of a link that carries the servo bus to a serial port -- for example a
second Cereb in wired mode on the same RS-485 bus -- and run the real dynamixel_sdk against the
near end. It answers PING, READ, WRITE, SYNC_READ and SYNC_WRITE for each of its IDs like an
XM430-W350-R, with a small control table: Goal Position written is Present Position read back.

Only for protocol and wiring tests: it answers after the PC's USB round trip (about 1 ms), not
within a real servo's 10-250 us return delay.

    PYTHONPATH=host python3 -m cereb.tools.fake_dynamixel /dev/ttyACM1 --ids 1 2 3
"""

import argparse
import struct
import threading

import serial

PING, READ, WRITE, SYNC_READ, SYNC_WRITE, STATUS = 0x01, 0x02, 0x03, 0x82, 0x83, 0x55
HEADER = b"\xff\xff\xfd\x00"
BROADCAST = 0xFE

MODEL_XM430_W350 = 1020
ADDR_MODEL, ADDR_FIRMWARE, ADDR_ID, ADDR_BAUD = 0, 6, 7, 8
ADDR_TORQUE_ENABLE, ADDR_GOAL_POSITION = 64, 116
ADDR_PRESENT_POSITION, ADDR_PRESENT_VOLTAGE, ADDR_PRESENT_TEMPERATURE = 132, 144, 146
TABLE_SIZE = 256


def crc16(data):
    """Dynamixel Protocol 2.0's CRC-16 (polynomial 0x8005, initial value 0, not reflected)."""
    crc = 0
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x8005) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def stuff(body):
    """Inserts 0xFD after every FF FF FD in the bytes after the header."""
    out = bytearray()
    for b in body:
        out.append(b)
        if out[-3:] == b"\xff\xff\xfd":
            out.append(0xFD)
    return bytes(out)


def unstuff(body):
    out = bytearray()
    i = 0
    while i < len(body):
        out.append(body[i])
        if out[-3:] == b"\xff\xff\xfd" and i + 1 < len(body) and body[i + 1] == 0xFD:
            i += 1
        i += 1
    return bytes(out)


def packet(dxl_id, instruction, params=b""):
    """A whole Protocol 2.0 packet: header, ID, length, instruction, stuffed params, CRC."""
    body = stuff(params)
    pkt = HEADER + bytes([dxl_id]) + struct.pack("<H", len(body) + 3) + bytes([instruction]) + body
    return pkt + struct.pack("<H", crc16(pkt))


class FakeServo:
    def __init__(self, dxl_id):
        self.id = dxl_id
        self.table = bytearray(TABLE_SIZE)
        struct.pack_into("<H", self.table, ADDR_MODEL, MODEL_XM430_W350)
        self.table[ADDR_FIRMWARE] = 48
        self.table[ADDR_ID] = dxl_id
        self.table[ADDR_BAUD] = 3  # 1 Mbit/s
        struct.pack_into("<i", self.table, ADDR_PRESENT_POSITION, 2048)
        struct.pack_into("<H", self.table, ADDR_PRESENT_VOLTAGE, 120)  # 12.0 V
        self.table[ADDR_PRESENT_TEMPERATURE] = 30

    def read(self, addr, length):
        return bytes(self.table[addr:addr + length])

    def write(self, addr, data):
        self.table[addr:addr + len(data)] = data
        if addr <= ADDR_GOAL_POSITION < addr + len(data):
            self.table[ADDR_PRESENT_POSITION:ADDR_PRESENT_POSITION + 4] = self.table[ADDR_GOAL_POSITION:ADDR_GOAL_POSITION + 4]

    def status(self, params=b""):
        return packet(self.id, STATUS, bytes([0]) + params)


class FakeBus:
    """Every FakeServo on one serial port. A SYNC_READ is answered in the order its IDs are
    listed, as real servos do."""

    def __init__(self, port, ids):
        self.ser = serial.Serial()
        self.ser.port = port
        self.ser.baudrate = 1000000  # a native-USB Cereb ignores it
        self.ser.timeout = 0.01
        self.ser.dtr = False  # opening with DTR/RTS low leaves an ESP32 board running
        self.ser.rts = False
        self.ser.open()
        self.servos = {i: FakeServo(i) for i in ids}
        self.buf = bytearray()
        self.requests = 0
        self.stop = threading.Event()

    def handle(self, dxl_id, instruction, params):
        self.requests += 1
        targets = sorted(self.servos) if dxl_id == BROADCAST else [dxl_id] if dxl_id in self.servos else []
        out = b""
        if instruction == PING:
            out = b"".join(self.servos[i].status(self.servos[i].read(ADDR_MODEL, 2) + bytes([48])) for i in targets)
        elif instruction == READ and dxl_id != BROADCAST and targets:
            addr, length = struct.unpack_from("<HH", params)
            out = self.servos[dxl_id].status(self.servos[dxl_id].read(addr, length))
        elif instruction == WRITE and targets:
            addr = struct.unpack_from("<H", params)[0]
            for i in targets:
                self.servos[i].write(addr, params[2:])
            if dxl_id != BROADCAST:
                out = self.servos[dxl_id].status()
        elif instruction == SYNC_READ:
            addr, length = struct.unpack_from("<HH", params)
            out = b"".join(self.servos[i].status(self.servos[i].read(addr, length)) for i in params[4:] if i in self.servos)
        elif instruction == SYNC_WRITE:
            addr, length = struct.unpack_from("<HH", params)
            for k in range(4, len(params) - length, length + 1):
                if params[k] in self.servos:
                    self.servos[params[k]].write(addr, params[k + 1:k + 1 + length])
        if out:
            self.ser.write(out)

    def parse(self):
        """Takes every whole, valid packet off the front of the buffer; skips junk."""
        while True:
            start = self.buf.find(HEADER)
            if start < 0:
                del self.buf[:-3]
                return
            del self.buf[:start]
            if len(self.buf) < 7:
                return
            length = struct.unpack_from("<H", self.buf, 5)[0]
            total = 7 + length
            if len(self.buf) < total:
                return
            pkt = bytes(self.buf[:total])
            del self.buf[:total]
            if struct.unpack_from("<H", pkt, total - 2)[0] != crc16(pkt[:-2]):
                continue
            self.handle(pkt[4], pkt[7], unstuff(pkt[8:-2]))

    def run(self):
        while not self.stop.is_set():
            data = self.ser.read(512)
            if data:
                self.buf += data
                self.parse()

    def start(self):
        t = threading.Thread(target=self.run, daemon=True)
        t.start()
        return t


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("port", help="serial port at the servo end of the link")
    ap.add_argument("--ids", type=int, nargs="+", default=[1], help="servo IDs to answer as (default: 1)")
    args = ap.parse_args()
    bus = FakeBus(args.port, args.ids)
    print(f"fake XM430-W350-R, IDs {args.ids}, on {args.port}; Ctrl-C to stop")
    try:
        bus.run()
    except KeyboardInterrupt:
        print(f"\n{bus.requests} requests answered or taken")


if __name__ == "__main__":
    main()
