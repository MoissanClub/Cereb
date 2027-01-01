# Roadmap

Current open problems are in [guides/troubleshooting.md](guides/troubleshooting.md) ("Known
limitations").

## Planned next

- **Paired mode with a CAN follower:** an SO-101 leader driving a PiPER, then DaMiao and
  RobStride arms (OpenArm, reBot), with no PC ("Later phases", Phase 3, below).
- **Torque feedback in paired mode, on the leader:** turn the follower's load (already in its
  50 Hz feedback) into torque limits on the leader's servos, as lerobot's
  `lerobot/teleoperators/torque_feedback.py` does, with no PC ([architecture.md](architecture.md) §4.1).
- **Paired mode for the LEAP Hand** (16 Dynamixel joints).
- **A wireless stop and a motor guard:** every node stops its arm at once, from a button, the
  phone or the PC, and the node watches its motors for overload, heat and stalls
  ("Wireless stop and motor guard", below).
- **Not yet tested on hardware:** a real RS-485 servo; 5 GHz CAN, CAN link loss and two CAN nodes
  on one Hub.
- **Carrier v3** (planned board): [hardware/carrier-v3/](../hardware/carrier-v3/README.md).

The sections below are the plan for the wireless stop and motor guard, then the record of the
RS-485 and CAN work: goals, designs, test procedures and results, kept where the code and guides
cite them.

## Wireless stop and motor guard (planned)

**Goal:** a node that stops its arm on a wireless command, and guards its motors against
overload, heat and stalls, with no PC involved. Proposed 2026-12-31; nothing built yet.

**Not an emergency stop.** A firmware feature on a radio link is not an E-stop in the sense of
ISO 13850 or ISO 13849, and Cereb isn't certified for use around people (README, "Safety").
The docs and the dashboard call it a **wireless stop**. A real power switch stays within reach;
a hardware power cut is step 3.

**Why on the node:**

- It sits on the motor bus, sees every servo reply, has a radio, and runs without the PC. The
  usual failures are on the PC side: Python hangs, a bad policy output, a laptop going to sleep.
- **Already there:**
  - message number 0xFF, reserved for a stop ([protocol.md](protocol.md));
  - the SO-101 gripper's protection registers, set in paired mode (`paired/so101_arm.cpp`:
    50% max torque, protection current, 25% torque when overloaded);
  - servo error flags (overload, overheat, voltage) counted from every reply
    (`feetech_packet.h`, `paired_mesh.cpp`);
  - the follower's load at 50 Hz in paired mode;
  - stop-and-hold when the page goes away for 1.5 s (`servo_tool`, `action_tool`), and a
    follower that holds when the leader is lost;
  - the PiPER's per-joint current and temperature, decoded by "Watch a PiPER" (`piper_watch.h`).
- The servos' own protections work per servo, and most arms run on the defaults. The node can
  add rules that need the whole arm: stalls (goal against present position), temperature trends,
  a PC that stopped sending, goal jumps.

### What "stop" does, per robot

| Robot | Stop action | Why |
|---|---|---|
| SO-101 | Hold: goal = present position, torque on, torque limit lowered | Torque off drops a raised arm |
| LEAP Hand | Torque off | Nothing falls |
| AgileX PiPER | Stop forwarding motion frames; the arm holds, enabled | `DisableArm`, `EmergencyStop` and `ResetPiper` cut power and a raised arm falls ("Testing on the PiPER") |
| Unknown robot (raw wired or wireless bridging) | Stop forwarding writes | The node doesn't know what's safe |

After a stop the node ignores every new goal, from the PC, the Hub or a leader, until it's
resumed.

### Step 1: wireless stop (firmware only)

- **Sources:** a stop remote (a Cereb board with a large button, on a battery); a Stop button on
  every board's page; the PC (a `cereb` command through the Hub, and `stop` on USB serial); the
  node's own button.
- **Message:** `MSG_STOP` = 0xFF, broadcast to the group.
  - Fields after the header: `kind` (1 byte: `STOP` or `ALIVE`), `source` (1 byte: remote,
    page, PC, node), `seq` (2 bytes, newer wins).
  - `STOP` repeats every 20 ms while the button is held, and for 1 s after, so one lost packet
    doesn't matter (broadcasts have no retries).
  - No `RESUME` message: resuming is local only (below).
- **Supervised mode** (a setting, off by default): the remote sends `ALIVE` every 50 ms, and a
  node that hears nothing for 200 ms stops. Jamming, a flat battery or a remote out of range then
  stops the arm.
- **Latched:** a stopped node stays stopped. It resumes only on a deliberate action: a 2 s press
  of the node's button, or Resume on its page. A paired follower then moves slowly to the leader,
  as it already does after a dropout.
- **Shown:** the LED (where the board has one), the page, the PC bridge's status line, and the
  diagnostics report, with the source of the stop.
- **Security:** ESP-NOW isn't encrypted here ([SECURITY.md](../SECURITY.md)). A forged `STOP`
  only stops the arm; with no `RESUME` message, nothing over the air can restart it.
- **Target:** under 50 ms from the button to the servo write. Estimate: radio a few ms, the
  node's loop, about 1-2 ms on a 1 Mbaud bus. To be measured.
- **Compatibility:** older boards ignore 0xFF, so a group needs every board updated; the page
  shows whether a node supports the stop.

### Step 2: motor guard

- **At boot:** set and read back protections on every joint, not only the gripper: max torque,
  protection current, overload torque, temperature limit, voltage limits. The page shows them.
- **Watch:**
  - error flags in every reply (passive, in every mode);
  - load and position at 50 Hz where the node owns the bus (paired mode, Actions);
  - temperature about once a second;
  - in wired and wireless bridging, the PC owns the bus: the node reads what the PC asks for, and
    its own reads go only in gaps that don't break lerobot's timing (to be measured first).
- **Rules, per joint, with time windows:**
  - load above a threshold for longer than a set time;
  - temperature within 5 °C of its limit;
  - stall: goal and present position far apart, under high load;
  - speed above a limit;
  - supply voltage sagging.
- **Graded response:** warn (page, LED, PC status), then lower the torque limit, then hold, then
  the robot's stop action.
- **Optional, off by default:** clamp goal positions to the calibration's limits, and limit how
  far a goal can jump per step. This changes what lerobot commands, so it stays opt-in and every
  clamp is counted.
- **Log:** each trip with its joint, rule and values, in the diagnostics report.
- **False trips:** a gripper holding an object reports overload in every reply while it lasts
  (`feetech_packet.h`). Overload flags alone never trip a stop; the rules need a time window.

### Step 3: a hardware power cut (carrier v3)

- A switch on the motor power, driven by the ESP32.
- A wired, normally closed stop-button input that cuts the power even if the firmware hangs.
- A hardware watchdog.
- For arms that fall without power: hold first, then cut after a delay.
- Changes the v3 plan: today its TTL and RS-485 ports are always on, with no switch
  ([hardware/carrier-v3/](../hardware/carrier-v3/README.md)).

### Tests

- **Fault injection:** the fake servos (`host/cereb/tools/fake_dynamixel.py`, the mock motor
  protocol) report overload, heat and stalls on cue.
- **Bench stall:** an SO-101 gripper closing on a block, guard on and off; temperature logged.
- **Stop latency:** button to servo write, from timestamps, and from a video of the arm.
- **Radio loss:** the remote switched off, out of range, and its battery pulled, in supervised
  mode.
- **False trips:** a week of ordinary teleop and lerobot recording with the guard on; every trip
  logged and reviewed.

### Open questions

- **Stop remote:** a dedicated button board, or the phone page first? Recommended: the page and
  the node's button first (no new hardware), then a button board.
- **SO-101 default:** hold at a lowered torque limit (recommended), or torque off?
- **Lowered torque limit on hold:** enough to hold a raised SO-101 against gravity; to be
  measured per joint.


## RS-485 support (carrier v2)

**Goal:** drive RS-485 servos (Dynamixel -R, Pro and P-series) in every node mode, the way the
TTL bus is driven today.

**Status (2026-10-29):** passes on two v2 carriers with XIAO ESP32-C5s, J5 to J5, JP4 open:
self-test 4/4 patterns at every rate 57,600 to 4M baud on both; cross-test 4/4 both ways at
every rate; wired mode with dynamixel_sdk against fake servos (`test_rs485_wired.py`), pings,
broadcast ping, write/read and 200 sync write + sync read rounds with 0 failures (10.5 ms
median). TTL regression on the SO-101, read-only: wired 1000/1000 sync reads (1.20 ms median),
wireless 1000/1000 (single 10.9 ms, sync 5.1 ms). Also passes with a XIAO ESP32-C3 carrier
against a C5 carrier: the same self-test, cross-test both ways and wired test, each board as the
fake servos in turn (10.6 ms median). Its first run sent nothing: the C3's D4 (RS485_DE) joint was
open, resoldered. Not yet: a real RS-485 servo.
No RS-485 arm or USB-RS485 adapter is available, so testing uses two v2 carriers (below).

**Why it is small:** on the v2 carriers RS-485 shares UART_TX/UART_RX with the TTL bus and
carries the same protocols. Only the direction pins differ:

| | transmit gate | receive gate |
|---|---|---|
| TTL (74AHC126) | TTL_TXEN, active high | TTL_RXEN, active high |
| RS-485 (SP3485) | RS485_DE, active high | RS485_RE_N, active low |

- **In the code:**
  - `firmware/src/motor/uart_bus.h` picks the bus at boot from `motor_bus`. With RS-485
    selected it also turns the 74AHC126 off both ways, so only the SP3485 drives UART_RX.
  - `HalfDuplexBus` and wired mode switch direction through it. In wired mode DE rides the
    UART's hardware RTS line, as TTL_TXEN does. So wired, wireless and paired mode,
    and the dashboard's bus scan, all run on RS-485 unchanged.
  - The dashboard and settings accept `motor_bus` `RS485` on boards with `CEREB_HAS_RS485`, and
    the baud list gains 2,000,000.
  - **Self-test** (`motor/rs485_check.h`, dashboard and USB serial `rs485test`): driver and
    receiver on together, so every byte loops back through the SP3485, at 57,600 to 4M baud.
    `rs485listen <baud> [ms]` is a receive-only window for the two-board test.
  - **Fake servos** (`host/cereb/tools/fake_dynamixel.py`): Protocol 2.0 XM430-W350-Rs on a
    serial port, answering ping, read, write, sync read and sync write. Its CRC and packets are
    checked against the Protocol 2.0 manual's examples.

### Testing without an RS-485 arm

The test rig is two v2 carriers on the Linux PC: J5 to J5, A to A, B to B, GND to GND (not the
power pin), JP4 open on both.

1. **One board, self-test:** `test_rs485.py /dev/ttyACM0`, nothing on J5. Checks the pins,
   the DE/RE_N polarity, the SP3485 and that the TTL buffer lets go of UART_RX.
2. **Two boards, Configuration Mode:** `test_rs485.py /dev/ttyACM0 /dev/ttyACM1`. At each
   baud rate, one board self-tests while the other listens and must hear all 4 patterns.
3. **Two boards, wired mode, real SDK:** both saved as Motor bus RS-485, Mode Wired, the
   same baud rate. `test_rs485_wired.py /dev/ttyACM0 /dev/ttyACM1` runs `dynamixel_sdk` on
   board A against fake servos on board B: ping, broadcast ping, write/read, and 200 rounds of
   sync write + sync read.
4. **TTL regression:** the direction pins changed for TTL too, so rerun `test_wired_motor.py`
   and `test_so101_raw_relay.py` on an SO-101.

The fake servos answer after the PC's USB round trip (about 1 ms), not a real servo's 10-250 us
return delay, so step 3 checks the protocol and the turnaround logic, not the tightest timing.
That needs a real -R servo, or a USB-RS485 adapter (about $5) as a reference.

## CAN bus support (carrier v2)

**Goal:** drive CAN arms from their own host software through Cereb, the way `wired` mode
already serves lerobot and the servo SDKs. The target arms are AgileX PiPER, Seeed reBot Arm
B601 (DaMiao or RobStride motors) and OpenArm (DaMiao). The first test arm is one AgileX
PiPER (see "First arm: AgileX PiPER" below). Wired (phase 1) and wireless (phase 2) CAN are done
and work with the PiPER (2026-10-30; how to use them: [guides/can.md](guides/can.md)). Paired
mode with a CAN follower (phase 3) comes next; see "Later phases" below.

### How the PC sees Cereb: slcan

The ESP32-C3's USB is the fixed USB-Serial/JTAG peripheral, so Cereb can't present itself as a
gs_usb / candleLight CAN adapter. The ESP32-C5 on v3 has the same peripheral. Cereb speaks
**slcan** (the Lawicel ASCII protocol) on its USB serial port instead:

- **On Linux:** `slcand` turns the port into an ordinary SocketCAN interface (`can0`). Tools
  that use SocketCAN then run unchanged: `cansend`/`candump`, python-can, PiPER's `piper_sdk`,
  OpenArm's `openarm_can`. Seeed's reBot software is not checked yet.
- **On macOS (and Windows):** there is no SocketCAN, but python-can's `slcan` interface opens
  the port directly. Frame tests, the motor simulator and the load test can run there; AgileX's
  newer pyAgxArm documents slcan for macOS. `slcand`, can-utils and `openarm_can` need Linux.
- **Classic CAN only:** mainline slcan has no CAN FD, which matches v2's SN65HVD230 (1 Mbit/s,
  classic only). OpenArm runs with `--no-fd`. CAN FD on v3 needs a different host link, decided
  with the v3 hardware.

### First arm: AgileX PiPER

One PiPER with a Pika gripper, driven today with `piper_sdk` through its own candleLight
adapter. What was measured on it or found in the SDK, and what it means for Cereb:

- **The arm:**
  - firmware `S-V1.7-3`, hardware `H-V1.2-1`;
  - stored joint limits J1 ±150°, J2 0–180°, J3 −170–0°, J4 ±100°, J5 ±70°, J6 ±180°
    (Cereb's SO-101 teleop clamps J6 to ±120°).
- **The bus:**
  - classic CAN at a fixed 1 Mbit/s, which v2's SN65HVD230 covers;
  - today the arm uses AgileX's candleLight (gs_usb) USB-CAN adapter, named `can_left` with
    `can_activate.sh`;
  - Cereb takes the adapter's place.
- **The gripper is on the same bus:** this Pika is wired through the CAN lines in its power
  connector.
  - With the arm enabled, the arm drives it from `GripperCtrl` (0x159), 0–70 mm commanded for
    about 0–78 mm of stroke, and overrides the Pika's own USB serial link.
  - Its feedback comes back as 0x2A8.
  - So one CAN bus carries all 6 joints and the gripper.
- **Commands** (piper_sdk 0.6.2, `C_PiperInterface_V2`), one sender thread at 200 Hz:
  - `MotionCtrl_2(0x01, 0x01, speed, 0x00)` (0x151) is resent every cycle;
  - then `JointCtrl` (0x155–0x157, 0.001° units);
  - then `GripperCtrl` (0x159);
  - that's about 1,000 frames/s to the arm.
- **Feedback:**
  - status 0x2A1, end pose 0x2A2–0x2A4, joints 0x2A5–0x2A7, gripper 0x2A8, motor and driver
    states 0x251–0x256 and 0x261–0x266, firmware 0x4AF;
  - about 3,000–3,040 frames/s in total (AgileX's Q&A);
  - with the commands, the bus carries about 4,000 frames/s, about half of 1 Mbit/s.
  - Over slcan that's about 90 kB/s of text from Cereb to the PC. That's within USB full
    speed, but the USB-Serial/JTAG's real throughput needs measuring (Phase 1, step 5).
- **Stopping safely** (measured on S-V1.7-3): when commands stop, the arm
  holds its position, motors enabled, for over a minute.
  - `DisableArm`, `EmergencyStop` and `ResetPiper` cut power, and a raised arm falls.
  - `MotionCtrl_1(0x01)` descends with damping and then ignores commands until a reset.
  - So "hold" is: stop sending, or keep sending the measured joints.
- **Leader mode:** a PiPER set up as a leader (teaching arm) sends no follower feedback until
  it's moved by hand. Both of these arms arrived that way and were switched to follower
  (`MasterSlaveConfig(0xFC,0,0,0)`).
  - A first check on a new arm: firmware answers but joint feedback is 0 Hz.
- **piper_sdk's own checks:**
  - With `can_auto_init` it opens SocketCAN by name, and `JudgeCanInfo` checks
    `/sys/class/net` and `ip -details link` for a 1M bit rate. A Cereb attached with
    `slcand` and `ip link set canN type can bitrate 1000000 up` passes (checked 2026-10-29),
    so a program that opens the candleLight by name opens Cereb the same way.
  - `C_PiperInterface_V2(can_auto_init=False)` plus `CreateCanBus(port, bustype="slcan",
    judge_flag=False)` opens python-can's `slcan` interface with no `slcand`, but it can't
    keep up with the arm: it reads the port a byte per system call, about 2,450 of 3,000
    frames/s, and Cereb drops the rest (`usb_dropped`) -- including the replies to
    piper_sdk's queries on connect. Use `slcand`.
- **Power:**
  - PiPER and the Pika run from the arm's 24 V supply.
  - The cable to Cereb's J6 carries CAN-H, CAN-L and GND only.
  - Termination: one 120 Ω end is in the arm. Close JP5 on Cereb only if the arm's adapter
    cable had its termination switched on; this needs checking on the arm.

### Phase 0: TWAI driver on the v2 carrier

**Status (2026-10-28):** self-test passes on a v2 carrier with a XIAO ESP32-C5 (ESP-IDF 5.5's
esp_twai driver, `motor/can_bus.cpp`): 8/8 frames at 1 Mbit/s, no bus errors, with JP5
closed. With JP5 open and nothing on J6 it only passes up to 125k: unterminated, the bus takes
~4 us to go back to recessive (timed on CAN_RX), longer than a bit at 250k and up -- which also
shows the self-test's frames go through the transceiver, not an internal loopback. Two C5
carriers, J6 to J6, JP5 closed on both: each hears the other's standard and extended frames at
1 Mbit/s and detects the bit rate (`test_can_phase0.py`, all passed, 3 runs). A C3 carrier,
then on Arduino 2.0.17's legacy TWAI driver, against a C5 carrier passes the same checks both
ways (3 runs, and 40 C3 -> C5 rounds with all 8 frames heard each time). Since the Arduino 3.3
migration every board uses esp_twai; the C3 passes 200 self-tests in a row on it.
- **In the code:**
  - the driver (`firmware/src/motor/can_bus.h`) and the board flags;
  - the `motor_bus`/`can_bitrate` settings on the dashboard;
  - a self-test and a listen-only pass (`motor/can_check.h`, dashboard and USB serial);
  - bit-rate unit tests.
- **Left for phase 1:** the active CAN scan, which needs the motor protocols.
- **Phase 1 groundwork done:** the slcan command parser, frame formatter and line reader
  (`firmware/src/transport/slcan.h`), unit-tested on the host.

- **Driver:** the C3's TWAI controller on `PIN_CAN_TX` (GPIO2) and `PIN_CAN_RX` (GPIO3) from
  `include/boards/cereb_carrier_v2_c3.h`.
  - Bit rates: 125k, 250k, 500k and 1M; default 1 Mbit/s.
  - Standard and extended IDs (RobStride uses 29-bit IDs).
  - Bus-off recovery, and error counters exposed for the dashboard.
- **Boot safety:** keep CAN_TX recessive until the driver is up. GPIO2 is a strapping pin
  held high by R10, and a low on CAN_TX jams the bus.
- **Board capability flags:** add `HAS_CAN` and `HAS_RS485` to the board headers. The
  dashboard offers only the buses a board has.
- **Motor bus setting:** a new setting with values `TTL`, `RS485` or `CAN`, plus `can_bitrate`
  next to the existing `baud_rate`.
  - Set it in the Configuration Mode dashboard, or in the settings JSON over USB serial
    (`"motor_bus":"CAN","can_bitrate":1000000`).
  - Default it from the device profile's protocol: DaMiao, RobStride and PiPER mean CAN, and
    Feetech means TTL. Dynamixel can be TTL or RS-485, so the user picks.
  - Only the selected bus's transceiver is enabled at boot. The others stay idle on their pull
    resistors, as they do today.
  - "One bus at a time" is a product rule, not a code assumption. v2 has separate pins for CAN
    and the UART buses, which later allows an SO leader and a CAN follower on one board.
- **CAN bus scan** in the dashboard, like the servo bus scan. List the IDs that answer, using
  each protocol's own query: a DaMiao enable/disable round trip, RobStride's get-ID, and PiPER's
  version frame.
- **Dashboard reminders:** termination (JP5) and the H/L swap (JP6/JP7) are solder jumpers, so
  the dashboard shows them as reminders, not settings.

### Phase 1: wired CAN (slcan over USB)

**Status: done (2026-10-30).** Works with a real AgileX PiPER (reads and slow joint moves;
"Testing on the PiPER", Results). Earlier (2026-10-29), on two v2 carriers, a XIAO ESP32-C3
against a C5, J6 to J6, JP5 closed:
- Phase 0 regression (`test_can_phase0.py`): passes 3/3.
- `test_can_slcan.py` passes 3/3: commands, 17 frames byte for byte each way, 20 frames each
  way at every bit rate 100k-1M, timestamps, listen-only, and 10 s of PiPER-rate load (A
  1,000 frames/s, B 3,000 frames/s) with every frame delivered in order and no drop counter
  moving. Host send to host receive under that load: median 1.6-1.8 ms, p99 1.9-2.7 ms,
  max 7.6 ms.
- Fixed on the way:
  - A frame now waits for a TX slot for 2 ms plus two frames' wire time. A flat 2 ms
    sometimes rejected the 17th+ frame of a burst at 100k (~1.3 ms per frame).
  - Opening the port resets the board (slcan answers 3-5 s later). `slcan_board.py` now polls
    `V` until it does.
  - The test's reader blocked in `read(4096)`, which showed as ~28 ms median latency. It now
    reads what is waiting.
- SocketCAN (`slcand` on kernel 7.0, `ip link set canN type can bitrate 1000000 up`):
  - standard, extended and remote frames both ways (`cansend`/`candump`);
  - sustained `cangen`, 1,000 to ~5,700 frames/s: 7 runs of 5,000 random frames, all
    delivered (one earlier run lost 1 of 5,000; cause not found);
  - **bursts are lossy:** `cangen -g 0` (5,000 frames as fast as the PC can write) delivers
    4-33%. The USB serial driver (Arduino HWCDC) has no flow control: once its 512-byte RX
    buffer is full it drops the rest of each USB packet instead of making the host wait. In
    ~7,500 received frames none was spliced from two lines (every received frame was one that
    was sent). A host must stay under the bus rate; PiPER's ~1,000 frames/s does;
  - **unplugged CAN-H/L for 20 s** under 1,000 frames/s: frames resumed within ms of
    reconnecting, no `slcand` restart. Frames sent meanwhile are dropped (all but the 16
    queued), plus 3-12 at a time for ~3 ms as the kernel's backlog arrives at once. No ACK
    keeps the sender error-passive, so this did not reach bus-off; real bus-off (e.g. CAN-H
    shorted to CAN-L) is untested.
- `slcan_board.py` now opens ports with DTR/RTS left high: setting them low first resets a
  C3/C5, which also cleared the counters `?` reports.
- piper_sdk 0.6.2 with no arm (`test_piper_sdk.py`): board A through `slcand` as `can0`,
  board B running the fake PiPER (`host/cereb/tools/fake_piper.py`, 3,040 feedback frames/s).
  Passes twice:
  - connect, firmware string and motor limits on the first query;
  - feedback 3,040 frames/s, joints 200 Hz;
  - 20 s of the 200 Hz command cycle (`MotionCtrl_2`, `JointCtrl`, `GripperCtrl`): all
    20,000 command frames reach the arm, joints follow within 0.17 deg, no counter moves;
  - `C_PiperInterface_V2("can0")` with its default checks accepts the `slcand` interface.
  - 30 min soak, the same setup (2026-10-29, 18:18-18:48): the fake sent 5,485,147 feedback
    frames and `can0` received exactly 5,485,147; piper_sdk sent 1,800,013 frames (1,800,000
    commands + 13 queries) and board B received exactly 1,800,013. No kernel or Cereb error
    or drop counter moved, joints within 0.24 deg of the commands throughout.
  piper_sdk 0.6.2 bug found: its six-motor limits container shares one default object, so
  `GetAllMotorAngleLimitMaxSpd()` shows the last motor's reply for every motor.
- The PiPER itself (2026-10-30): read-only and a slow 5 deg J6 move pass; see "Testing on the
  PiPER", Results. Not yet: real bus-off, larger motion.

- **In the code:**
  - `firmware/src/transport/slcan_bridge.cpp`: in `wired` mode with `motor_bus` CAN, the USB
    serial port speaks slcan instead of passing raw servo-bus bytes:
    - frames both ways;
    - open, listen-only and close (`O`/`L`/`C`), bit rate (`S3`–`S8`, 100k–1M), status `F`,
      version `V`, serial number `N` (the MAC's last two bytes), timestamps `Z0`/`Z1`.
  - The channel starts closed, at the saved `can_bitrate` until the host sends `Sn`.
  - Frames received from the bus go to USB as soon as they arrive, whole frames only. A frame
    the host isn't reading is dropped and counted, never half-written.
  - **Counters instead of the dashboard:** wired mode has no dashboard, so Cereb's own `?`
    command replies `?{json}` with the counters: frames each way, `tx_rejected`, `tx_failed`,
    `rx_missed`, `rx_overrun`, `usb_dropped`, `bus_off_count`, TEC/REC. Kernel slcan and
    python-can ignore that line.
  - slcan parsing and formatting (`slcan.h`) are dependency-free, unit-tested by
    `run_native.sh`.
- **Not yet:**
  - the motor simulator (step 4 below);
  - the CAN bus scan on the dashboard;
  - error frames over slcan (kernel slcan's `e` lines).

### Testing without an arm (2026-10-29: two v2 boards and the Linux PC)

The test rig: J6 to J6, CAN-H/CAN-L/GND only, with JP5 closed on both boards (120 Ω at each
end). The test scripts are in `host/tests/hardware/`.

1. **Phase 0 regression:** `test_can_phase0.py` (self-test, then each board listening while
   the other sends). It runs in Configuration Mode, so do it before switching the boards to
   wired CAN.
2. **Unit tests:** `run_native.sh`, slcan encode/decode on the host.
3. **slcan, two boards:** both set to Motor bus CAN and Mode Wired on the dashboard.
   `test_can_slcan.py` speaks slcan directly (no `slcand`, so it also runs on macOS) and
   checks:
   - commands, and what's refused;
   - standard and extended IDs at their limits, every length 0–8, remote frames, byte for byte;
   - 20 frames each way at every bit rate;
   - timestamps;
   - listen-only;
   - a load test at PiPER's rate (step 5).
4. **SocketCAN with `slcand`:** the same boards as `can0` and `can1` with can-utils:
   - `cansend` and `candump`;
   - `cangen` for load;
   - bus-off and recovery: pull CAN-H/CAN-L while `cangen` runs, put it back, and frames
     resume (the `?` counters show `bus_off_count`; kernel slcan reports no bus state);
   - piper_sdk with no arm: `C_PiperInterface_V2("can0").ConnectPort()` must not refuse the
     slcan interface (`JudgeCanInfo`), and `candump can1` shows its queries. That answers
     whether tomorrow needs `judge_flag=False`.
5. **Load test:** PiPER's rate, A sending 1,000 frames/s (commands) while B sends 3,000
   frames/s (feedback), 10 s. Every frame must arrive in order and no drop counter may move.
   Record the host-to-host latency (median, p99, max).
6. **Motor simulator:** PiPER done (`host/cereb/tools/fake_piper.py`, run by
   `test_piper_sdk.py`). It reports firmware `S-VFAKE1`, and the test sends motion commands
   only to an arm reporting that. DaMiao MIT mode and RobStride (for `openarm_can --no-fd`)
   are still to write.

Testing Cereb against Cereb can hide a bug both boards share, such as identical wrong bit
timing. So tomorrow starts with step 7's first part, Cereb against the PiPER's own candleLight
adapter, before Cereb drives the arm.

### Testing on the PiPER (2026-10-30)

A checklist; tick each line, and stop at the first failure. The owner stays at the arm with the
E-stop in reach from step 8.4 on.

**Results (2026-10-30):**
- **Reference, the arm on its own candleLight (gs_usb, `can0`):** about 3,040 frames/s,
  ERROR-ACTIVE, no errors. piper_sdk: firmware `S-V1.7-3`, joints and gripper at 200 Hz,
  STANDBY, NORMAL, error 0, teaching off, motors 1-6 at 23.0 V, disabled, no driver errors.
- **Through Cereb (C5 carrier, wired, slcan at 1 Mbit/s):** the same 20 IDs (0x251-0x256 and
  0x2A1-0x2A8 at 200 Hz each, 0x261-0x266 at 40 Hz), about 3,056 frames/s. Over 2 s, 0 bus
  errors, 0 `rx_missed`, 0 `usb_dropped`, and `tx_frames` 0 (it only ACKed).
- **piper_sdk through Cereb** (`slcand` as `can1`): the same firmware, pose (J1-J6 0.08,
  -1.30, 0.55, 2.83, 18.61, 0.00 deg, gripper 68.0 mm), status and motor readings as through
  the candleLight; joints 200 Hz. The only frame sent was the firmware query.
- **Listen-only alone on the bus hears one frame:** with no other node to ACK, the arm resends
  its first frame (0x2A4) forever, about 7,500 per second, and that is all a listen-only
  Cereb hears. Open normally (`O`): Cereb then ACKs and still sends no frames. The
  Configuration Mode `canlisten` is listen-only too.
- **First try heard nothing:** J6 wasn't on the arm's CAN pair (0 frames, 0 bus errors at
  every bit rate). The candleLight showed the arm was fine; rewiring J6 fixed it.
- **First motion, wired** (`can1`, owner at the arm): enable in place, then J6 alone 0 -> 5 deg
  -> 0 at 10% speed, ramped over 3 s each way, the other joints held at their measured angles.
  All six enabled in 0.08 s; J6 followed within 0.1 deg and returned to 0.00; `can1` stayed
  ERROR-ACTIVE with 0 errors. Afterwards the arm holds, enabled (never disabled in software).
- **Enable moves joints that rest outside their limits:** after power-off J2 rests at about
  -1.3 to -1.5 deg (limit >= 0) and J3 sometimes at +0.5 (limit <= 0). Commanding the measured
  angle on enable moved each to its limit, 1.3-1.5 deg. A motion program should clamp its hold
  targets to the joint limits.
- **Wireless** (Hub `13:E4` bridge, the C5 in Mode Wireless, 2.4 GHz, `slcand` on the bridge's
  PTY as `can_w`): 9,120 frames in 3 s (about 3,040/s, the same 20 IDs and rates), piper_sdk
  reads firmware, joints at 200 Hz and status. The same J6 move: enabled in 0.07 s, followed
  within 0.1 deg as wired, `can_w` ERROR-ACTIVE. Bridge: 3,413 command frames in 902 batches to
  the node; 123,521 feedback frames in 16,255 batches from it, 0 gaps, 0 PTY dropped.
- **Gripper reading changed across a power cycle:** 68.0 mm before, 4.4 mm after, with no
  gripper command sent. Not explained yet (moved by hand, or re-zeroed at power-up).
- **Not yet:** step 7 (Cereb against the candleLight), step 8.5 counters, larger motion,
  a full teleop session.

**Bring:**
- one v2 carrier (C3 or C5) already set to Motor bus CAN, bit rate 1,000,000, Mode Wired;
  both tested ones (2026-10-29) are;
- a USB cable, and a CAN cable with **CAN-H, CAN-L and GND only**. J6's power pin is always
  live, and the arm has its own 24 V supply;
- the PiPER's own candleLight (gs_usb) adapter, for step 7;
- a multimeter;
- the Linux PC with can-utils and a venv with `piper_sdk==0.6.2 python-can pyserial`.

**Rules for the day:**
- `piper_sdk` reaches Cereb through `slcand` only. python-can's own `slcan` interface can't
  keep up with the arm's 3,000 frames/s (Phase 1 status).
- `tools/slcan_up.sh PORT NAME` attaches the board; it needs a terminal for `sudo`.
- Never send `DisableArm`, `EmergencyStop` or `ResetPiper` with the arm raised: they cut power
  and it falls. "Hold" is stop sending, or send the measured joints.
- The Cereb's settings are only changed with the arm unpowered.

**7. Reference check, no arm** (Cereb against the candleLight: catches a bug two Cerebs share)
1. Cereb J6 to the candleLight's CAN-H/L/GND. Two terminations: JP5 closed and the
   candleLight's 120 Ω on. With both unpowered, CAN-H to CAN-L measures about 60 Ω.
2. `sudo ip link set can1 type can bitrate 1000000 && sudo ip link set can1 up` (candleLight),
   `sudo tools/slcan_up.sh /dev/serial/by-id/<cereb> can0`.
3. `candump -L can1` while `cansend can0 123#DEADBEEF` and `cansend can0 12345678#0102`;
   then the other way. Every frame arrives unchanged.
4. Load: `cangen can0 -g 1 -I r -L 8 -D r -n 10000` with `candump -L can1` counting, then the
   other way; all 10,000 arrive. Nothing faster than the bus (`-g 0` is lossy by design).
5. Nothing heard either way: check H/L first (JP6/JP7 straight; swap the two wires to test),
   then termination.

**8. The PiPER through Cereb**
1. **Wire with the arm off:** the arm's CAN in place of its candleLight. Termination: one
   120 Ω is in the arm. With everything unpowered, CAN-H to CAN-L:
   - about 120 Ω: only the arm's; close JP5;
   - about 60 Ω with JP5 open: the arm's cable already has the other end; leave JP5 open.
2. **Power the arm, attach Cereb:** `sudo tools/slcan_up.sh /dev/serial/by-id/<cereb>
   can_left` (the name the arm's own adapter had).
3. **Listen only first:** `candump -n 3000 can_left | awk '{print $2}' | sort | uniq -c`.
   Expect 0x2A1-0x2A8, 0x251-0x256 and 0x261-0x266, about 3,000 frames/s in total
   (`timeout 5 candump can_left | wc -l` about 15,000).
   - Nothing at all: H/L, termination or bit rate.
   - Only 0x2A4, over and over: nothing ACKs (Cereb listen-only, no other node); open
     normally.
   - The arm answers a firmware query but sends no joint feedback (0x2A5): it is set up as a
     leader; switch it to follower (`MasterSlaveConfig(0xFC,0,0,0)`) before going on.
4. **Read-only check** with piper_sdk on `can_left`: firmware `S-V1.7-3`, joint feedback
   at about 200 Hz, the gripper reported. No motion.
5. **Counters:** `sudo pkill -x slcand`, then
   `PYTHONPATH=host python3 host/tests/hardware/test_can_slcan.py --counters PORT`
   (reading them no longer resets the board): `usb_dropped`, `rx_missed`, `tx_rejected`,
   `tx_failed` and `bus_off_count` all 0, `tec`/`rec` 0. Then attach again (step 8.2).
6. **Motion, owner at the arm:** a health check (enable state, no errors), then a slow jog
   of one joint. Watch `ip -s -d link show can_left` for errors while it moves; read the counters
   again afterwards (step 8.5).
7. **Record:** results and counters in the Phase 1 status line; anything that differs from
   the fake PiPER (`host/cereb/tools/fake_piper.py`) goes into the fake.

### Later phases (designed, not planned in detail)

- **Phase 2, wireless:** [wireless-can.md](wireless-can.md). The wireless bridge offers each
  CAN node as an slcan PTY for `slcand`; CAN frames travel in batches of up to 21 per ESP-NOW
  packet, sized by the radio probe ([history/measurements.md](history/measurements.md)).
  - **Status: done (2026-10-30).** With no arm it passes commands, frames both ways,
    timestamps, and 30 s at PiPER's rate; with the real PiPER, see below.
  - **Load results:** PC -> bus 0 lost, median 2.1 ms; bus -> PC 0.02% lost over the radio
    (counted, not resent), median 3.2 ms.
  - **piper_sdk soak:** piper_sdk through it for 30 min against the fake PiPER passes. Losses:
    commands 0.001% (the Hub's send queue), feedback 0.02% (radio), all counted. This needed a
    0.3 ms batching linger in the bridge.
  - **Phase 1 bug found on the way:** a wired board's USB RX overflow could close its channel.
    Fixed with an 8 KB buffer and a `bad_lines` counter.
  - **The real PiPER (2026-10-30):** reads and a slow 5 deg J6 move over 2.4 GHz, 0 batch
    gaps ("Testing on the PiPER", Results).
  - **Not yet tested:** 5 GHz, link loss, two CAN nodes on one Hub.
- **Phase 3, paired mode with a CAN follower and an SO-101 leader:**
  - **Drivers:** PiPER's arm-level protocol first (the first test arm), then DaMiao MIT mode
    and RobStride for reBot and OpenArm.
    - The PiPER driver sends piper_sdk's usual cycle at 200 Hz: MotionCtrl_2, JointCtrl,
      GripperCtrl.
    - It reads 0x2A1 and 0x2A5–0x2A8.
    - It refuses an arm in leader mode.
    - The SO-101's gripper maps to the Pika through `GripperCtrl`.
  - **Interface:** a joint-level batch interface (all joints, radians, kp/kd), because PiPER
    is arm-level and MIT mode is not per-ID position.
  - **Joint mapping:** a follower-side table in the profile, with each follower joint set to a
    leader joint (scale, offset, sign, limits), a fixed angle, or the gripper.
    - PiPER with J4 (forearm roll) held at 0 has the SO-101's joint layout.
    - OpenArm holds two joints and needs its joint axes checked first.
  - **Safety:**
    - velocity and acceleration limits;
    - a slow move to the leader's pose on enable;
    - position clamps;
    - a link-loss watchdog that holds;
    - SW1 long press stops the follower.
    - What "hold" and "stop" mean depends on the arm.
      - **PiPER:** stop sending, or send the measured joints; it holds, enabled.
        `DisableArm`, `EmergencyStop` and `ResetPiper` cut power and the arm falls, so the
        node never sends them on its own, and `MotionCtrl_1` (damped descent) is only an
        operator action.
      - **DaMiao and RobStride:** hold with damping, and disable only at a supported pose.
- **Power when the arm has its own supply:** J6's power pin is always live, so use a cable with
  only CAN-H, CAN-L and GND. A full XT30 (2+2) cable would put the two supplies in parallel.

## Switching the run mode with the BOOT button

Done differently (2026-10-16): the mode is chosen with the BOOT button in Configuration Mode,
where the dashboard can show it, instead of a Run Mode menu that would need an LED. See
[guides/configuring.md](guides/configuring.md), "Choosing the run mode with the BOOT button".
A Run Mode menu still needs feedback hardware: the XIAO ESP32-C3 and the Waveshare HAT (A) have
no LED the firmware can drive.
