# Wired mode (USB passthrough to the motor bus)

In `wired` mode a node is a plain USB-to-servo-bus adapter, a drop-in replacement for a ROBOTIS
U2D2 or a Feetech FE-URT-1. Whatever the PC sends on the node's USB serial port goes onto the
motor bus, and the servos' replies come back, byte for byte. Host software (lerobot,
`scservo_sdk`, `dynamixel_sdk`, LEAP_Hand_API) needs no changes: point it at the node's port.
No Hub and no radio are involved.

## Setting it up

1. Put the node in Configuration AP Mode and open its dashboard ([configuring.md](configuring.md)).
2. Set **Mode** to *Wired*, and **Motor bus baud rate** to the servos' rate: 1,000,000 for an
   SO-101, 4,000,000 for a LEAP Hand. Save; the node reboots into wired mode.
   Or in the settings JSON: `"node_mode":"WIRED","baud_rate":1000000`.
3. Use the node's USB port (e.g. `/dev/ttyACM0`) wherever the host software asks for the
   servo adapter's port, at the servos' baud rate as usual.

## The baud rate on the USB side

- **XIAO ESP32-C3 and C5 boards:** their USB is native, so the port has no real speed. The
  host can open it at any baud rate; only the motor-bus baud rate set on the dashboard counts.
- **Waveshare Bus Servo Driver HAT (A):** its USB goes through a CH343 USB-UART chip, so the
  speed is real. In wired mode the firmware runs that port at the motor baud rate, which is the
  rate lerobot and the motor SDKs open the port at anyway. (In every other mode the HAT's port
  runs at 921600, `CEREB_HOST_SERIAL_BAUD`.)

## Things to know

- **No status line.** The USB port carries only motor-bus bytes, so wired mode prints nothing
  after boot; anything else would corrupt the host's traffic. The LED shows whether bus traffic
  is flowing.
- **Getting back to Configuration Mode:** hold BOOT for 3 seconds, or type `config` + Enter
  within 2 seconds of a reset (the boot prompt comes before the passthrough starts).
- **Opening the port resets the node** on the C3 boards (their USB reset line), so the first
  fraction of a second after opening is the node booting. lerobot and the SDKs cope with this;
  a script of your own should wait about 2 seconds after opening.
- **Direction switching** (who drives the half-duplex bus when) is done by the UART's RS485
  mode on the C3 boards and by the HAT's own circuit on the HAT:
  [architecture.md](../architecture.md) §3.1, [boards.md](../boards.md).

## Checking it

With the arm powered, from the repo root (needs the `[servos]` extra:
`pip install -e "host[servos]"`):

```bash
python3 host/tests/hardware/test_wired_motor.py /dev/ttyACM0 1    # ping + read one servo (no motion)
python3 host/tests/hardware/test_leaphand.py /dev/ttyACM0         # LEAP Hand: ping + read all 16
python3 host/tests/hardware/test_sync_arm.py /dev/ttyACM0         # SO-101 sync_read/sync_write -- MOVES the arm
```

Bench results: 0 failures in 12,000 SO-101 sync_reads on the first validated setup; 3 in
12,000 on the current leader arm, the same with older firmware, so that is its wiring
([history/bring-up-notes.md](../history/bring-up-notes.md), §7 Phase 2).
