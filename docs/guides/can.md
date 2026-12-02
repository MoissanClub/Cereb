# CAN: a Cereb as a SocketCAN interface (wired or wireless)

With Motor bus set to CAN, a Cereb node is a classic CAN adapter on its J6 connector. On a
Linux PC it shows up as an ordinary SocketCAN interface (`can0`, `can_left`, ...), so anything
that talks SocketCAN uses it unchanged: [can-utils](https://github.com/linux-can/can-utils),
python-can, AgileX's [`piper_sdk`](https://github.com/agilexrobotics/piper_sdk),
[lerobot](https://github.com/huggingface/lerobot)'s CAN motor buses.

- **Wired:** the node's USB port speaks slcan; `slcand` turns it into a SocketCAN interface.
  No Hub, no radio.
- **Wireless:** the node talks to a Hub over ESP-NOW. `cereb-wireless-bridge` gives each CAN
  node an slcan pseudo-terminal (`/tmp/cereb/can-XXXX`), and `slcand` turns that into a
  SocketCAN interface. One Hub serves several CAN nodes, one interface each.

Tested (2026-10-30) with an AgileX PiPER on a XIAO ESP32-C5 carrier v2, both ways: piper_sdk
reads at 200 Hz, and slow joint moves. Design and numbers: [wireless-can.md](../wireless-can.md),
[roadmap.md](../roadmap.md) ("Phase 1", "Testing on the PiPER").

## What it can and can't do

- **Classic CAN only,** 11- and 29-bit IDs, data and remote frames, up to 8 bytes. No CAN FD.
- **Bit rates:** 1M, 800k, 500k, 250k, 125k, 100k (1M by default).
- **One motor bus per board:** a CAN node doesn't also drive TTL/RS-485 servos.
- **Speed:** a PiPER's full traffic (about 3,000 feedback frames/s in, 1,000 command frames/s
  out) passes both ways.
  - **Latency, host to host:** wired median 1.6-1.8 ms. Wireless: PC -> bus median 2.1 ms,
    bus -> PC 3.2 ms.
  - **Loss:** wireless feedback loses about 0.02% over the radio. It is counted, not resent;
    a 200 Hz stream doesn't notice.
- **Linux only** for SocketCAN. python-can's own `slcan` interface (macOS, Windows) can open
  the wired port or the wireless PTY directly, but it can't keep up with 3,000 frames/s.

## 1. Wiring

- **J6:** CAN-H, CAN-L and GND only. J6's power pin is always live; never connect it to the
  arm's supply. The arm runs from its own supply.
- **Termination (JP5):** a CAN bus needs 120 Ω at each end. With everything unpowered, measure
  CAN-H to CAN-L:
  - about 120 Ω: only the arm's own resistor; close JP5;
  - about 60 Ω with JP5 open: both ends are already there; leave JP5 open.
- **H/L swapped** (JP6/JP7 straight): shows as bus errors, not silence.

## 2. Setting up the board

On the node's dashboard ([configuring.md](configuring.md)):

| Setting | Wired | Wireless |
|---|---|---|
| Motor bus | CAN | CAN |
| CAN bit rate | the arm's (PiPER: 1,000,000) | the same |
| Mode | Wired | Wireless |
| Group | -- | the Hub's group |

Wireless also needs a Hub in `bridge` mode in the same group, on the PC's USB. Change the
settings with the arm unpowered (or at rest): the board reboots.

The boot log confirms the mode:
- wired: "wired CAN: slcan over USB";
- wireless: a `[wireless_can]` line in each status report.

## 3a. Wired: attach the board

- **Needs:** Linux 6.0 or later (kernel slcan) and can-utils for `slcand`.

```bash
sudo apt install can-utils
sudo tools/slcan_up.sh /dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_<MAC>-if00 can0
```

- Use the `/dev/serial/by-id/` name; `ttyACMx` numbers change.
- [`tools/slcan_up.sh`](../../tools/slcan_up.sh) `PORT NAME [bitrate]` runs `slcand`, sets
  the bit rate and brings the interface up. Don't use `slcand -o -c -s8` instead: if the board
  is still booting (just flashed, settings just saved), those commands are lost and the
  interface stays silent. If that happened, stop `slcand` and run `slcan_up.sh` again.
- It needs `sudo` in a terminal.
- Stop it with `sudo pkill -x slcand`; this stops every `slcand`.

## 3b. Wireless: start the bridge, attach the node

[Install the host tools](getting-started.md#install-the-host-tools) first; they provide
`cereb-wireless-bridge`.

```bash
cereb-wireless-bridge            # leave it running
# [bridge] node_index=0  mac=38:44:BE:BF:BB:A8  CAN  -> /dev/pts/2  (/tmp/cereb/can-BBA8)
sudo tools/slcan_up.sh /tmp/cereb/can-BBA8 can_w
```

- **More than one serial port:** give the Hub's with `--hub-port PORT`.
- The `can-XXXX` name is the node's MAC's last four hex digits, so it stays the same across
  restarts.
- **Restarting the bridge** gives the PTY a new `/dev/pts` number. Stop `slcand` and run
  `slcan_up.sh` again.
- **Several CAN nodes:** each gets its own `can-XXXX`; attach each under its own name
  (`can_left`, `can_right`).
- **Bridge statistics:** `echo stats > /tmp/cereb/control`. They are printed in the bridge's
  output: frames each way, batch gaps (radio loss), PTY drops.

## 4. Check it before using it

```bash
ip -details link show can0          # "can state ERROR-ACTIVE", bitrate 1000000
candump can0                        # the arm's frames
timeout 5 candump can0 | wc -l      # PiPER: about 15,000 (3,000 frames/s)
```

- **Nothing at all:** wiring, H/L, termination or bit rate. Is the arm powered?
- **Only one ID, over and over** (a PiPER: 0x2A4): nothing on the bus acknowledges, so the arm
  resends its first frame forever. Happens when Cereb is the only other node and is open
  listen-only. Open normally (the default): Cereb ACKs but sends nothing.

## 5. Using it from other programs

Every program below opens the interface by name. Nothing in it needs to know about Cereb.

**can-utils and python-can:**
```bash
cansend can0 123#DEADBEEF
```
```python
import can
bus = can.Bus(interface="socketcan", channel="can_w")
print(bus.recv(1.0))
```

**AgileX `piper_sdk`** (`pip install piper_sdk==0.6.2 python-can`):
```python
from piper_sdk import C_PiperInterface_V2
piper = C_PiperInterface_V2("can_w")     # or the wired name
piper.ConnectPort()
print(piper.GetPiperFirmwareVersion(), piper.GetArmJointMsgs())
```
- `C_PiperInterface_V2`'s default checks accept a Cereb interface.
- Its scripts (`piper_sdk/demo`) and other AgileX code that takes an interface name work the
  same way. Give them Cereb's name.
- **Skip AgileX's `can_activate.sh`/`can_config.sh`** (in piper_sdk's `piper_sdk/` folder).
  They set up AgileX's own USB adapter; `slcan_up.sh` has already set up Cereb's interface.
- **Not tried yet:** AgileX's ROS packages. They take the interface as a parameter, so they
  should work the same way.

**A program that expects a fixed interface name** (for example `can_left`): attach the node
under that name (`sudo tools/slcan_up.sh /tmp/cereb/can-BBA8 can_left`).

**Cereb's SO-101 -> PiPER teleop:** `--piper can_w`
([so101-piper-teleop.md](so101-piper-teleop.md)).

**lerobot:** lerobot 0.5.2 (checked 2026-12-01) has no PiPER robot. Its CAN motor buses
(`lerobot/motors/damiao`, `robstride`, used by OpenArm) open SocketCAN by name, so a Cereb
interface goes where they ask for the CAN port, e.g. `--robot.port=can_w`. Two differences:
- **CAN FD is off.** lerobot's DaMiao and RobStride buses use CAN FD by default and Cereb is
  classic CAN only: pass `--robot.use_can_fd=false`. The motors must also be set to classic
  CAN at the same bit rate.
- **Skip `lerobot-setup-can`:** it sets up FD adapters; `slcan_up.sh` has already set up
  Cereb's interface.
- **Not tried yet** with a DaMiao or RobStride arm.

## 6. Safety with a real arm

- **Before any motion:** do the read-only check (step 4), with someone at the arm.
- **Don't disable a raised PiPER:** `DisableArm`, `EmergencyStop` and `ResetPiper` cut power
  and the arm falls. To hold, stop sending (it holds its last target) or send the measured
  joints.
- **Joints outside their limits move on enable:** a powered-off PiPER can rest slightly
  outside them (J2 at -1.5° against a limit of 0°). On enable, it moves those joints to the
  limit. Clamp hold targets to the limits.
- **If the link drops** (radio, unplugged USB): commands stop and the PiPER holds its last
  target. Plan for that in your program; Cereb doesn't stop the arm for you.

## Counters and debugging

- **Wired:** stop `slcand`, then `PYTHONPATH=host python3
  host/tests/hardware/test_can_slcan.py --counters PORT`
  ([test_can_slcan.py](../../host/tests/hardware/test_can_slcan.py)). It shows:
  - `tx_failed`, `rx_missed`, `usb_dropped`, `tx_rejected`;
  - `bus_off_count`, `tec`/`rec`;
  - `bad_lines`.
- **Wireless:**
  - `echo stats > /tmp/cereb/control` for the bridge;
  - on the Hub and the node, the `[status]`/`[wireless_can]` lines on their USB consoles.
- **What the counters mean:**
  - `usb_dropped`: USB to the PC too slow;
  - `rx_missed`: the board's RX queue overflowed;
  - `tx_rejected`: the PC sent faster than the bus;
  - `tx_failed`/`tec`: frames not acknowledged (wiring, or nothing else on the bus).
- **More:** [troubleshooting.md](troubleshooting.md).
