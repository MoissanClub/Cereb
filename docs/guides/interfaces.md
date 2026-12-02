# Motor buses: TTL, RS-485 and CAN

A node connects to its robot through one motor bus, set by **Motor bus** on the dashboard
([configuring.md](configuring.md)). The bus is independent of the mode: the same bus works in
each mode that supports it.

| Motor bus | Servos and arms | Boards | Wired | Wireless | Paired |
|---|---|---|---|---|---|
| **TTL** (half-duplex serial) | Feetech STS ([SO-101](https://github.com/TheRobotStudio/SO-ARM100)), Dynamixel X-series TTL ([LEAP Hand](https://leaphand.com)) | every board | yes | yes | SO-101 |
| **RS-485** | Dynamixel -R models and other RS-485 servos | Cereb carrier v2 | yes | yes | SO-101 |
| **CAN** | AgileX PiPER; any classic CAN device | Cereb carrier v2 | yes (slcan) | yes | not yet |

One bus per board at a time: a CAN node doesn't also drive TTL servos.

## TTL and RS-485

- **Protocols:**
  - **Wired:** any; the node copies bytes both ways.
  - **Wireless:** Feetech STS, Dynamixel 1.0 and 2.0 packets (the bridge and the node split
    the stream into packets).
  - **Paired:** an SO-101 arm (Feetech STS3215) only so far.
  - **Dashboard Actions:** the LEAP Hand crawl (Dynamixel 2.0)
    ([configuring.md](configuring.md#actions-the-leap-hand-crawl)).
- **Baud rate:** the servos' rate, set on the dashboard: 1,000,000 for an SO-101, 4,000,000 for
  a LEAP Hand, 57,600 for Dynamixel's factory default; also 9,600, 115,200, 2,000,000 and
  3,000,000.
- **Host software,** unchanged: [lerobot](https://github.com/huggingface/lerobot),
  `scservo_sdk`, `dynamixel_sdk`, [LEAP_Hand_API](https://github.com/leap-hand/LEAP_Hand_API).
- **Checking the bus:** the dashboard's Tools tab, **Scan bus**, finds Feetech and Dynamixel
  (Protocol 2.0 and 1.0) servos at the common baud rates ([configuring.md](configuring.md#scanning-the-motor-bus)).
- **RS-485** works exactly like TTL; only the line driver differs. It has passed board-to-board
  tests at 57,600 to 4,000,000 baud, but not yet with a real RS-485 servo. The carrier's
  self-test: [configuring.md](configuring.md#rs-485-self-test-v2-carrier).
- **Direction switching** of the half-duplex bus: the carrier's UART on the Cereb carriers, the
  board's own circuit on the HAT and the Seeed board ([boards.md](../boards.md)).

## CAN

- **Classic CAN** (no CAN FD), 100 kbit/s to 1 Mbit/s, set by **CAN bit rate**.
- **On the PC** it's a SocketCAN interface on Linux, so can-utils, python-can and
  [`piper_sdk`](https://github.com/agilexrobotics/piper_sdk) work unchanged.
- **Wiring, termination, setup and the PiPER's safety notes:** [CAN guide](can.md).
- **An SO-101 leader driving a PiPER** through one Hub, from the PC:
  [so101-piper-teleop.md](so101-piper-teleop.md) (tested against a simulated PiPER only so far).

## Choosing a board

[Supported boards](../../README.md#hardware), with pins and circuits in [boards.md](../boards.md).
For RS-485 or CAN you need the [Cereb carrier v2](../../hardware/carrier-v2/README.md).
