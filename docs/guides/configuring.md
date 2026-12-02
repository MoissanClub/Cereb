# Configuring a board (Configuration Mode → Run Mode)

A board that was never saved (new, or after an erase or a full image) starts in **Configuration
Mode**: it runs its own WiFi network, `Cereb-XXXX` (named from its MAC), and a web dashboard.
Once saved, it starts in **Run Mode**: no WiFi network or dashboard, [ESP-NOW](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-reference/network/esp_now.html) only.

## The dashboard

1. **Join** the board's `Cereb-XXXX` WiFi (open, no password) from a phone or PC.
2. **Open** http://192.168.4.1/.
3. **Setup tab:** pick the role and mode, then the fields that mode uses (below).
4. **Save & reboot.** The board restarts in Run Mode with those settings.
5. **Repeat** for every other board.

**Node**, in each mode:

<table><tr><th>Wired</th><th>Wireless</th><th>Paired</th></tr><tr><td valign="top"><img src="../images/dashboard-setup-node-wired.png" width="220" alt="Setup tab: Node, Wired"></td><td valign="top"><img src="../images/dashboard-setup-node-wireless.png" width="220" alt="Setup tab: Node, Wireless"></td><td valign="top"><img src="../images/dashboard-setup-node-paired.png" width="220" alt="Setup tab: Node, Paired"></td></tr></table>

**Hub**, in each mode:

<table><tr><th>Bridge</th><th>Monitor</th><th>Dongle</th><th>Hotspot</th></tr><tr><td valign="top"><img src="../images/dashboard-setup-hub-bridge.png" width="180" alt="Setup tab: Hub, Bridge"></td><td valign="top"><img src="../images/dashboard-setup-hub-monitor.png" width="180" alt="Setup tab: Hub, Monitor"></td><td valign="top"><img src="../images/dashboard-setup-hub-dongle.png" width="180" alt="Setup tab: Hub, Dongle"></td><td valign="top"><img src="../images/dashboard-setup-hub-hotspot.png" width="180" alt="Setup tab: Hub, Hotspot"></td></tr></table>

Screenshots: the dashboard on a phone, from [`tools/dashboard_preview.py`](../../tools/dashboard_preview.py)'s sample data; `node tools/dashboard_screenshots.mjs` makes them again.

Roles and modes ([architecture.md, "At a glance"](../architecture.md#at-a-glance)):

- **Node:** `paired` (a leader arm drives a follower directly; no Hub, or a `monitor` Hub to
  watch), `wireless` (the PC's motor bus over the air, through a `bridge` Hub), `wired` (a USB
  adapter for the motor bus; no radio).
- **Hub:** `bridge` (the PC's USB link to `wireless` nodes), `monitor` (listens to a paired pair,
  never transmits), or the PC's WiFi: `dongle` (joins a network) or `hotspot` (runs one); see
  [usb-wifi.md](usb-wifi.md).

The hint under the selected mode says which Hub mode it goes with.

The page works on a phone or a desktop browser and follows the device's light or dark setting.
The header names the board (Node or Hub, the last four hex digits of its MAC); its dot turns grey
when the board stops answering. Three tabs:

- **Setup:** role and mode, then only the fields that mode uses: arm role, robot, motor bus,
  baud rate or CAN bit rate. **Radio** (group, WiFi band, channel) is folded; its line shows the
  current values. **Save & reboot** appears once something changed; with no changes it reads
  **Reboot**, which restarts into Run Mode as saved. A board never saved shows **Save & reboot**
  even unchanged: it only leaves Configuration Mode once saved.
- **Tools:** for a node, the tools for the motor bus picked on Setup: **Scan bus** (TTL or
  RS-485) with **Test** for each servo found, the RS-485 self-test, or CAN **Listen**,
  **Self-test** and **Watch PiPER**. **Identify** drives the LED on boards that have one.
- **Device:** firmware, board, chip, MAC and running slot, diagnostics, and the firmware update
  ([ota-and-releases.md](ota-and-releases.md)).

Which settings each node mode uses:

| Mode | Robot | Role | Group | Baud |
|---|---|---|---|---|
| paired | yes: [SO-101](https://github.com/TheRobotStudio/SO-ARM100), or Mock for testing; picking it sets the bus and baud rate | yes: Auto, Leader or Follower | yes | yes |
| wireless | optional: a label in the node list, and picks the [Actions](#actions-the-leap-hand-crawl); **Other** for any robot | only names the PC link (`leader-XXXX`) | yes | yes |
| wired | optional: picks the [Actions](#actions-the-leap-hand-crawl); **Other** for any robot | no | no (no radio) | yes |

- **Role (paired):** Auto negotiates between two nodes; pin Leader and Follower for more than
  two nodes (for example two pairs side by side, with [groups](#groups-several-sets-of-boards-side-by-side)).
- **Motor bus:** TTL, RS-485 or CAN; only the buses the board has (RS-485 and CAN: the v2
  carriers). RS-485 runs every node mode, as TTL does. CAN runs in wired mode (slcan over USB)
  and wireless mode, not yet paired ([can.md](can.md)).

The page only uses the JSON API ([below](#api)), which scripts can call too. To work on the page
without a board: `python3 tools/dashboard_preview.py` serves it with a fake API at
http://localhost:8080/.

## Back into Configuration Mode

- **Over USB:** open the board's serial port at 115200
  ([finding it](getting-started.md#finding-the-serial-port)), for example
  `python3 -m serial.tools.miniterm PORT 115200`, and reset the board. Within 2 s of
  `[main] configured; type 'config' + Enter, or press and hold the BOOT button, within 2s to
  re-enter Configuration AP Mode for this boot...`, type `config` and press Enter.
- **With the button:** hold it during that 2 s window, or hold it for 3 s in Run Mode. Which
  button: PAIR on the v2 carriers (on a C5 carrier the XIAO's BOOT works too); the XIAO's BOOT on
  the Seeed board and on a bare XIAO; BOOT (GPIO0) on the HAT.
- **Never hold the button while the board resets or powers up:** it is also a boot strap (GPIO9
  on the C3, GPIO28 on the C5, GPIO0 on the ESP32) and puts the chip in download mode
  ([bring-up notes, §3.4.1](../history/bring-up-notes.md#341-hub-bridge-implementation-status-bench-validated-on-hardware)).
- This lasts one boot; settings stay as saved until you save again.

## LED

Boards with a status LED (the v2 carriers, the Seeed board with a C5) show the state; the HAT
and the Seeed board with a C3 have none (use USB serial or the dashboard).

- **Node:** solid = Configuration Mode; slow blink = Run Mode, unpaired; fast blink = Run Mode,
  paired. Run Mode starts with the mode's blink code (1-4 blinks,
  [below](#choosing-the-run-mode-with-the-boot-button)).
- **Hub:** solid while waiting for the first node; fast blink once a node has registered.

## Groups: several sets of boards side by side

Every board has a **group** number (0-255, default 0; the dashboard's Group field, or `group`
in the [API](#api)). Each packet a board sends carries it, and a board ignores every
packet from another group, so it only pairs with, registers with or monitors boards of its own
group:

| Set of boards | Give them all the same group |
|---|---|
| A paired-mode pair, plus its monitor Hub if any | e.g. pair A = 1, pair B = 2 |
| A bridge Hub and its wireless nodes | e.g. PC 1's Hub and arms = 3 |

Within a group, paired mode still uses the pinned Leader/Follower roles, so pin one LEADER and one
FOLLOWER per group. Boards left at group 0 behave exactly as before groups existed. Changing a
board's group is a dashboard setting, so swapping a board in means setting its number. Each
board's status line shows its group and how many packets it dropped from other groups
("other-group packets"): a rising count with nothing paired usually means a group is mistyped.

## Verifying it's working

Watch a board's USB serial output at 115200 baud (`python3 -m serial.tools.miniterm PORT 115200`): in Run Mode it prints a status line every 2 seconds, for example

```
[status] group 0, paired leader: poses sent 1520, feedback received 1519, arm errors 0, rx queue drops 0, round_trip_us=2138
[status] group 0, unpaired, beaconing... (other-group packets 12)
[status] group 0, wireless, hub=registered, hub_clock_offset_us=..., hub_round_trip_us=...
[status] hub, group 0, mode=monitor, active=1, other-group packets 0
```

- `group` — this board's group; `other-group packets` — packets heard from other groups and
  ignored (see "Groups" above).
- `paired leader`/`paired follower` — paired; poses and feedback should both climb at 50/s.
- `round_trip_us` — node-to-node ESP-NOW latency ([architecture.md §4.2](../architecture.md#42-time-sync)).
- `hub=registered` — a wireless node found its group's bridge Hub.

Wired mode prints no status line, since its serial port carries the motor bus.

From the PC, with the [host tools](getting-started.md#install-the-host-tools):

- **Bridge Hub:** `cereb-list-nodes PORT` lists the nodes registered with it.
- **Monitor Hub:** `cereb-paired-monitor --hub-port PORT` shows the pair it hears.

## Scanning the motor bus

<img src="../images/dashboard-tools-scan.png" width="240" alt="Tools tab: Scan bus found 6 servos">

The **Scan bus** button (Tools tab, nodes only) finds what is on the board's motor bus. It
pings every ID (0-252) in Feetech/Dynamixel 1.0 format at 1M, 500k, 115,200 and 57,600 baud,
and in Dynamixel 2.0 format at 4M, 3M, 2M, 1M and 57,600 baud, about 4 s in all. It sends only
pings and reads: nothing moves and torque is left as it is. It scans the bus the form's
**Motor bus** shows, TTL or RS-485, without saving first. Typing `scan` + Enter on USB serial
in Configuration Mode does the same on the saved bus and prints the result.

For each servo it reports the protocol, baud rate, ID, model number (and its name when known,
e.g. `STS3215` = 777, `XC330-M288` = 1240) and present input voltage. When the bus looks like
one of the supported robots -- 6 Feetech servos at IDs 1-6 (SO-101) or 16 Dynamixels (LEAP
Hand), all at one baud rate -- it suggests that robot and baud rate; **Use these settings**
fills them in, and **Save & reboot** keeps them. It cannot tell a leader arm from a follower, or
check calibration.

`POST /api/scan_bus` returns the same as JSON:
`{"found":[{"protocol":"FEETECH","baud_rate":1000000,"id":1,"model":777,"model_name":"STS3215","voltage":6.1},...],"scanned":[...],"ms":3947,"suggested":{"device_type":"SO101_ARM","baud_rate":1000000}}`.

### Testing one servo

**Test** on a row of the scan's results opens a card for that servo, for debugging: its
position, load, current, speed, supply voltage and temperature, about 6 times a second, with a
10 s graph of position and load.

- **Torque starts off.** Turn the joint by hand and watch the readings; nothing is written.
- **Torque on** first sets the goal to the present position, so nothing jumps. The slider then
  moves the servo, inside its own position limits (the SO-101's calibration), at the **Speed
  limit** (30 deg/s at first) and, on a Feetech, under the **Torque limit** (30% at first).
- **If the page stops** (phone locked, WiFi lost) for 1.5 s with torque on, the servo stops
  where it is and keeps holding. It doesn't let go: a raised arm would drop.
- **Torque off**, **Close**, a new scan, Save & reboot, a firmware update or the BOOT button's
  reboot all turn torque off (the page asks first when torque is on: a raised joint drops) and
  put back the speed and torque limits the servo had, so Run Mode starts from its own settings.
  A servo that already had torque on when opened keeps holding, at its own torque limit.
- One servo at a time. Feetech STS (SO-101) and Dynamixel X in position mode; not CAN motors.
- **Tested (2026-11-18):** an SO-101 leader's servos (STS3215): readings on servos 1, 3 and 6;
  the gripper moved 3-5 deg each way at 10 deg/s, held when the page stopped, and came back
  under the slider; Torque off and Close. Dynamixel servos are not yet tested on hardware.

`POST /api/servo` with `{"protocol","baud_rate","id","motor_bus"}` from the scan and, when they
change, `"torque"`, `"goal"` (steps), `"speed_dps"` (0 = full speed) or `"torque_limit"` (%);
`{"release":true}` closes the servo. It answers with the readings:
`{"ok":true,"position":2089,"goal":2089,"torque":false,"load_pct":0,"current_ma":0,"speed_dps":0,"voltage":6.1,"temp_c":23,"moving":false,"min":629,"max":3341,"steps_per_rev":4096,"speed_limit_dps":30,"torque_limit":30,"held":false,...}`,
or `{"ok":false,"error":"..."}`.

### Actions: the LEAP Hand crawl

<img src="../images/dashboard-tools-action.png" width="240" alt="Tools tab: Actions, crawling">

**Actions** (Tools tab, nodes on TTL or RS-485) are built-in programs that move the node's
robot. Steps for people: [quickstart](../quickstart/leap-crawl.md).

- **Each action is for one robot:** the card lists only those for the **Robot** picked on
  Setup (no need to save it first), and the board refuses a start for another one: the LEAP
  Hand crawl below, the SO-101's [teach and replay](#teach-and-replay-so-101); none yet for
  **Other**.

- **The actions:** the LEAP Hand crawl, in two gaits. Index, Middle and Ring are the legs, the
  thumb a kickstand.
  - **Crawl, legs together:** all three legs push and swing at once.
  - **Crawl, one leg at a time:** the wave gait, legs a third of a cycle apart.
- **A run:**
  1. **Set up the motors:** current-based position mode, the LEAP Hand's recommended gains and
     current limit (P 600, I 0, D 200, 3/4 of P and D on the side joints, 350 mA). Each
     goal is set to where the motor is before torque comes on, so nothing jumps. If any of the
     16 motors doesn't answer, nothing moves and torque goes off again.
  2. **Ramp** to the open hand (1 s), **crawl** for 30 s (1 s per gait cycle, 50 updates a
     second), then **stand**: all three legs forward, holding with torque on.
- **Baud rate:** the action's own, 4,000,000 for the LEAP Hand, whatever **Baud rate** says on
  Setup.
- **Stop** ends the crawl early, in the standing pose. **Relax** turns torque off on all 16
  motors (the page asks first: a raised finger drops). **Check** reads every motor's angle,
  torque and hardware error, changing nothing.
- **If the page stops** (phone locked, WiFi lost) for 1.5 s during a run, it stops as Stop
  would: the hand stands and holds.
- **Leaving Configuration Mode** (Save & reboot, Reboot, a firmware update, the BOOT button)
  turns torque off.
- **One user of the bus at a time:** an action holding the hand blocks Scan bus and Test, and
  a servo held by Test blocks Start.
- **The gait** ([`leap_crawl_gait.cpp`](../../firmware/src/motor/leap_crawl_gait.cpp)) is a port
  of the project author's [`leap_hand_walk.py`](https://github.com/jrklab/LEAP_Hand_API/blob/leaphand_bringup/python/leap_hand_walk.py)
  (Apache-2.0, in their LEAP_Hand_API fork, branch `leaphand_bringup`). `tools/check.sh` compares
  the two tick for tick where that fork is checked out (`LEAP_WALK_DIR`).
- **Tested (2026-10-13, as controller mode in firmware 0.4):** a XIAO node on a LEAP Hand at
  4,000,000 baud: ramp, 30 s crawl, stand, hold; the hand crawled. Not yet tested from the
  dashboard ([bring-up notes](../history/bring-up-notes.md)).

`POST /api/action` with `{}` returns the list and the state:
`{"ok":true,"actions":[{"id":"LEAP_CRAWL","arm":"LEAP_HAND","robot":"LEAP Hand","name":"Crawl, legs together"},...],"state":"crawl","action":"LEAP_CRAWL","elapsed_s":12,"duration_s":30}`
(states: `idle`, `ramp`, `crawl`, `stand`, `holding`, `error` with `error`). Each request also
counts as the page still being there. `{"start":"LEAP_CRAWL","arm":"LEAP_HAND"}` or
`"LEAP_CRAWL_WAVE"` (`arm` is the page's Robot, a `device_type` name; another one is refused),
`{"stop":true}`, `{"relax":true}` and `{"check":true}` (adds `"motors":[{"id":0,"ok":true,"deg":12,"torque":false},...]`)
do the rest; `"motor_bus":"RS485"` runs it on RS-485.

On USB serial in Configuration Mode: `action crawl`, `action wave`, `action stop`,
`action relax`, `action check` and `action status`. A run started there isn't stopped when the
dashboard goes away.

### Teach and replay (SO-101)

<img src="../images/dashboard-tools-teach.png" width="240" alt="Tools tab: Actions, teach and replay, playing">

With **Robot** set to **SO-101 arm**, **Teach and replay** records a motion moved by hand and
plays it back. Steps for people: [quickstart](../quickstart/teach-replay.md).

- **Record:** torque goes off on all six joints, and the pose is read 50 times a second until
  **Stop**, or 30 s. It goes into the chosen slot, **Recording 1-3**, kept on the board's flash
  (LittleFS, `/teach/N.bin`, about 18 KB each) through reboots and power cuts.
- **Play** or **Loop:**
  1. The arm is set up like lerobot's SO follower (position mode, P/I/D 16/0/32, the gripper's
     torque and current limits; the same as a paired follower). Each goal is set to where the
     joint is before torque comes on.
  2. It moves to the recording's first pose at the follower's soft-start speed (at most about
     88 deg/s).
  3. It plays the motion at the recorded speed and holds the last pose. **Loop** goes back to
     the first pose the same way, and again.
- **Poses are lerobot-normalized** (each joint -100..100, the gripper 0..100, from the arm's
  own calibration), so a recording plays on another calibrated SO-101 too: download it from one
  board, upload it on the other.
- **Needs the arm calibrated with lerobot** (the ranges in the servos' position limits) and IDs
  1-6. It runs at 1,000,000 baud, whatever Setup's Baud rate says.
- **Stop** ends a recording (it's saved) or a replay (the arm holds where it is). **Relax**
  turns torque off (the page asks first: a raised arm drops). If the page stops for 1.5 s, it
  stops the same way; leaving Configuration Mode turns torque off.
- **Leader arms** play back too, slowly and weakly: their servos are geared for being moved by
  hand. Playing sets the gripper's limits and the P/I/D gains in the servos' EEPROM, as lerobot
  does for a follower; a leader works as before afterwards (lerobot turns its torque off).
- **Download** saves a slot as CSV: a `#` comment line, the column names
  (`t,shoulder_pan,shoulder_lift,elbow_flex,wrist_flex,wrist_roll,gripper`), then one row per
  frame, 50 a second. **Upload** takes the same, with or without the `t` column, up to 30 s;
  values outside the ranges are clamped.
- **Not yet tested on an arm.**

`POST /api/teach` with `{}` returns the state and the slots:
`{"ok":true,"state":"playing","slot":1,"elapsed_s":3.6,"duration_s":12.4,"loop":true,"slots":[12.4,null,null]}`
(states: `idle`, `recording` with `elapsed_s` and `max_s`, `to_start`, `playing`, `holding`).
`{"record":true,"slot":N}`, `{"play":true,"slot":N}` (`"loop":true` to repeat), `{"stop":true}`,
`{"relax":true}` and `{"delete":true,"slot":N}` do the rest; `"motor_bus":"RS485"` runs it on
RS-485. `GET /api/teach/csv?slot=N` downloads a slot, and a file upload to
`POST /api/teach/csv?slot=N` replaces it.

### CAN checks (v2 carrier)

With **Motor bus** set to CAN, the scan box offers two checks instead. Both run at once; you
don't need to save first.

- **Self-test** checks the board alone: the CAN controller, its two pins and the transceiver.
  - It sends 8 frames in the controller's no-ACK self-test mode and checks that each comes back
    unchanged. The frames alternate standard and extended IDs and range from 0 to 8 data bytes.
  - It runs at the CAN bit rate the form shows.
  - The frames do go out on the bus (IDs 0x7FF and 0x1FFFFFFx, which no target arm uses), so
    run it with nothing on the CAN port or on an idle bus.
  - `POST /api/can_selftest` with `{"can_bitrate":1000000}` returns
    `{"ok":true,"bitrate":1000000,"sent":8,"received":8,"mismatched":0,"ms":3,"stats":{...}}`.
    On a failure, `error` says which part to check.
- **Listen** receives only, for 400 ms at each bit rate from 1M down to 100k (about 2.5 s in
  all), and lists the IDs it hears at each rate.
  - It never drives the bus, not even an ACK, so it is safe on a live bus.
  - It finds devices that transmit on their own: AgileX PiPER streams its joint feedback.
    Motors that only answer commands (DaMiao, RobStride) stay silent until a later phase adds
    an active scan.
  - `POST /api/can_listen` returns
    `{"rates":[{"bitrate":1000000,"frames":N,"bus_errors":N,"ids":[{"id":N,"extended":false,"count":N},...]},...],"detected_bitrate":1000000,"ms":N}`.

On USB serial in Configuration Mode, `cantest` runs the self-test at the saved CAN bit rate and
`canlisten` runs the listen pass.

### Watching a PiPER (v2 carrier)

**Watch PiPER** shows an AgileX PiPER's own feedback, live: control mode, arm status, joint
limit and communication errors, supply voltage, and for each joint its angle, motor current,
motor and driver temperature, and driver state (enabled, or the faults it reports), plus the
gripper's opening and torque.

- **Receive only:** the CAN driver runs listen-only and sends nothing, not even an ACK. It
  can't move, enable or disable the arm, so it is safe on a live arm, also while piper_sdk
  drives it from the PC through another adapter.
- **Something else must ACK the arm's frames:** with Cereb alone on the bus, the arm repeats
  one frame (0x2A4) and the panel says so. Connect the PC's CAN adapter (or another node) too.
- **Bit rate:** the one the form shows (Listen finds it). Values more than a second old are
  greyed; the panel closes its listener when you press Close, after 5 s without the page, or
  when Listen or Self-test runs.
- **Decoding:** as [piper_sdk](https://github.com/agilexrobotics/piper_sdk) 0.6.2
  ([`piper_watch.cpp`](../../firmware/src/motor/piper_watch.cpp) lists the IDs and units).
- `POST /api/piper` with `{"can_bitrate":1000000}` returns
  `{"ok":true,"bitrate":1000000,"fps":N,"frames":N,"piper_frames":N,"last_frame_ms":N,"status":{...},"joints":[{"deg":N,"current_a":N,"motor_c":N,"driver_c":N,"flags":N,...}x6],"gripper":{...}}`;
  `{"release":true}` closes it.

### RS-485 self-test (v2 carrier)

With **Motor bus** set to RS-485, the scan box adds **RS-485 self-test**. It runs at once; you
don't need to save first.

- It checks the board alone: the SP3485 transceiver, its two enable pins (DE and RE_N) and
  that the TTL buffer has let go of the shared UART_RX line.
- Driver and receiver are both turned on, so every byte sent comes straight back through the
  transceiver. It sends a 64-byte pattern 4 times at each of 57,600, 115,200, 1M, 2M, 3M and
  4M baud and checks every copy. Nothing on the RS-485 port is needed.
- The bytes do go out on A/B, but the pattern never contains `FF FF`, the start of every
  Dynamixel and Feetech packet, so servos left on the bus ignore it.
- `POST /api/rs485_selftest` returns
  `{"ok":true,"rates":[{"baud":57600,"ok":true,"sent":4,"received":4,"mismatched":0},...],"ms":N}`.
  On a failure, `error` says which part to check.

On USB serial in Configuration Mode, `rs485test` runs it at every rate and `rs485test 1000000`
at one. `rs485listen 1000000 600` receives only, for 600 ms (default 500) at that rate, and
counts the bytes and whole self-test patterns it hears; `host/tests/hardware/test_rs485.py`
uses it to check one board hearing another.

**Termination and bias:** JP4 puts 120 Ω across A/B. Leave it open on a short bench cable.
Closed with nothing driving the bus, A and B sit at 0 V apart and the receiver can read noise
as bytes; the bias resistors R21/R22 that prevent this are not fitted. On a long bus, close
JP4 at both ends and fit R21/R22 on one board.

## Choosing the run mode with the BOOT button

In Configuration Mode the button picks the run mode without the dashboard. Which button:
[Back into Configuration Mode](#back-into-configuration-mode). Press it only once the board is
running: held during a reset (or while plugging in), it puts the chip in download mode.

| Gesture | Result |
|---|---|
| Short press (under 1 s) | Select the next mode: wired -> wireless -> paired -> wired. The first press always selects wired, so N presses select the Nth. A Hub: bridge -> monitor -> dongle -> hotspot. The LED blinks the selected mode's number (below). |
| Hold 2 s or longer, then release | Save the selected mode and reboot into Run Mode. With nothing selected: reboot into Run Mode unchanged. |
| (Run Mode) hold 3 s | Back into Configuration Mode, as before. |

**LED blink code.** After each short press the LED goes dark, blinks N times for the Nth mode,
then returns to solid on. When the board starts Run Mode it plays its mode's code once the same
way, before the usual slow/fast blink:

| Blinks | Node | Hub |
|---|---|---|
| 1 | wired | bridge |
| 2 | wireless | monitor |
| 3 | paired | dongle |
| 4 | | hotspot |

After a button save (or an unchanged exit) the board skips the 2 s boot window for that one
boot, so a press right after the reboot doesn't send it back into Configuration Mode.
The button is read from about 1 s after the board restarts into Configuration Mode; the
dashboard's WiFi comes up about 3 s later (it scans 2.4 GHz for a quiet channel first), and shows
the selection made so far.
Only the mode changes; robot, baud rate, role and group stay as saved on
the dashboard. A board never configured refuses to save ("set the robot on the dashboard
first"). Each step is printed on USB serial, and the dashboard shows the selection and follows it
in its Mode list. Nothing happens until BOOT is released, so the board never restarts with BOOT
held (which would enter the ESP32's download mode). Saving paired mode on a follower makes it
pair and move its arm on the next boot, as saving it on the dashboard does.

## Radio channel

All boards of one network (a Hub and its nodes, or a paired-mode pair and its monitor Hub) talk
on one channel, 2.4 GHz unless they're all set to 5 GHz ("WiFi band" below). Only the board
that owns the network chooses it, on its dashboard (Radio, "Channel"; JSON `"channel"`: 0 = Auto,
or 1-11; on 5 GHz 36, 40, 44 or 48):

- a **Hub** in bridge mode, or a paired-mode node with role pinned to **Leader**: Auto (the
  default) takes the quietest channel by a WiFi scan at boot; a set channel is used as is.
- a **Hub in monitor mode**: Auto listens on each channel in turn until it hears its group's
  paired-mode traffic.

Every other board (wireless nodes, followers, Auto-role paired nodes) finds the channel itself:
it hops through the band's channels until it hears its Hub or leader, stays there, and hops again if it loses
it -- so a node can't be set to a different channel from its Hub. Finding it takes up to ~17 s
(a Hub announces itself every second). Status lines show the current channel.

Neighbouring channels overlap, so a board can hear its Hub or leader from the channel next to
it, where packets get lost. Hub announces and a leader's pairing packets carry the channel they
are on, and a board that hears them from elsewhere moves there before registering or pairing
(`[radio] heard the leader from channel 5; it is on channel 6 -- moving there`). Boards with
older firmware don't send the channel; then this check is skipped.

A **monitor Hub** on Auto can't be told the channel (it never transmits, and pose and feedback
packets don't carry it), and a node close to it is heard several channels away. So when it
first hears the pair it counts packets for 0.4 s on every channel of its band and settles on the busiest
once two rounds agree, ~9 s (`[radio] pair heard on channel 10; packets in 400 ms: ... --
staying on 6`). It does this again whenever the pair goes quiet for 3 s.

Auto judges channels by the WiFi networks it can see. Interference from things that aren't
WiFi networks (it came in bursts in our tests) doesn't show up in that scan; on our bench
channel 1, which Auto picks there, did far better than channel 6 (3 vs 184 failed reads in 30
minutes, [measurements.md](../history/measurements.md)).

## WiFi band

Boards with a dual-band chip -- today the Cereb carrier v2 with a XIAO ESP32-C5
(`cereb-carrier-v2-c5`) -- can run ESP-NOW on 5 GHz instead of 2.4 GHz: the dashboard's "WiFi
band" (JSON `"wifi_band"`: `"2G"`, the default, or `"5G"`). The dashboard shows it only on those
boards, and a 2.4 GHz-only board refuses `"5G"` (HTTP 400).

- **Every board of a network must be on the same band**: boards on different bands never hear
  each other. A 5 GHz network is therefore C5 boards only -- Hub, leader, follower and monitor.
- On 5 GHz the channels are **36, 40, 44 and 48** (or Auto, the quietest of them), the UNII-1
  channels allowed nearly everywhere without radar detection. Followers and wireless nodes hop
  through those four.
- ESP-NOW sends at **6 Mbps** on both bands (`CEREB_ESPNOW_PHY_RATE`,
  `CEREB_ESPNOW_PHY_RATE_5G` in [`config.h`](../../firmware/include/config.h)). Range is shorter on 5 GHz; the band is usually
  much quieter.
- Configuration Mode's dashboard network stays on 2.4 GHz whatever the band is set to, so any
  phone or laptop can join it. Its channel scan covers 2.4 GHz only.
  - **Timing on a C5:** about 5 s from reset to `Cereb-XXXX`; about 8 s from a 3 s BOOT hold
    in Run Mode.
  - **Before 2026-10-30:** the C5 also scanned 5 GHz, ran past the scan timeout twice, and took
    26 s.
- The boot log shows the band (`[radio] band 5 GHz`); status lines show the channel.

## API

The dashboard's JSON API, in [`firmware/src/system/web_gateway.cpp`](../../firmware/src/system/web_gateway.cpp):
`GET`/`POST /api/settings`, `GET /api/status`, `GET /api/info`, and the tools above. A paired
node, for example:

```bash
curl -X POST -H "Content-Type: application/json" http://192.168.4.1/api/settings \
  -d '{"device_role":"NODE","device_type":"SO101_ARM","node_mode":"PAIRED","role_pinned":"AUTO"}'
```

- `device_role`: `NODE` or `HUB`.
- `device_type` (Node, the dashboard's Robot): `SO101_ARM`, `LEAP_HAND`, `OTHER` (any other
  robot; not with `PAIRED`) or `MOCK` (no motors, paired testing). Left out: `MOCK` with
  `PAIRED`, `OTHER` otherwise. A board saved as `MOCK` in wired or wireless mode reads back as
  `OTHER`.
- `node_mode` (Node): `PAIRED`, `WIRELESS` or `WIRED`. A board saved in the removed `CONTROLLER`
  mode starts as `PAIRED`; its crawl is now an [action](#actions-the-leap-hand-crawl).
- `role_pinned` (Node, paired): `AUTO`, `LEADER` or `FOLLOWER`.
- `hub_mode` (Hub): `BRIDGE`, `MONITOR`, `DONGLE` or `HOTSPOT`; the WiFi fields of the last two
  (`dongle_ssid`, `dongle_band`, `hotspot_ssid`, ...): [usb-wifi.md](usb-wifi.md).
- `group`: 0-255, default 0 ([Groups](#groups-several-sets-of-boards-side-by-side)).
- `channel`, `wifi_band`: [Radio channel](#radio-channel), [WiFi band](#wifi-band).
- `motor_bus` (Node): `TTL` (default), `RS485` or `CAN`; `RS485` and `CAN` only on boards that
  have them, `CAN` only with `WIRED` or `WIRELESS`.
- `baud_rate` (TTL, RS-485): default 1000000.
- `can_bitrate` (CAN): 100000, 125000, 250000, 500000, 800000 or 1000000 (default). In wired CAN
  mode the USB port speaks slcan, and the channel starts closed until the host opens it
  ([can.md](can.md)).

Names are exact and upper-case. A field left out takes its default; an unknown value (`SO101`,
`hub`) is refused with HTTP 400 naming the field and its allowed values, and nothing is saved.
The board then restarts in Run Mode.
