# Cereb architecture

How Cereb works today: the roles and modes, what travels where, and how the firmware is put
together. Packet layouts are in [protocol.md](protocol.md), boards and pins in
[boards.md](boards.md), wireless CAN in detail in [wireless-can.md](wireless-can.md), and the
broadcast/unicast choices in [broadcast-streams.md](broadcast-streams.md).

**Section numbers** (§3.4, §6.5, ...) are the ones code comments cite. They come from the
[original specification](history/original-spec.md), and each number still covers the same
topic here; the spec's sub-sections that went into the history notes (§3.4.1, §4.1.1, §4.2.3's
measurements, §7) are in [history/](history/bring-up-notes.md).

## At a glance

- **Boards:** ESP32-C3, ESP32-C5 (2.4 and 5 GHz) or ESP32 modules on a board with a motor-bus
  interface ([boards.md](boards.md)). One firmware image per board, the same whatever the board
  is used for.
- **Radio:** ESP-NOW only (Espressif's connectionless 802.11 frames, up to 250 bytes), at a
  fixed 6 Mbps. No WiFi network, router or IP in normal operation.
- **Two operating states:** **Configuration Mode** (the board's own open WiFi network and web
  dashboard, nothing else) and **Run Mode** (the configured job, no web server). §6.5.
- **Two roles:** a **node** sits on a robot's motor bus; a **Hub** sits on a PC's USB.
- **Modes:**

| Role | Mode | What it does | § |
|---|---|---|---|
| node | `wired` | USB-to-motor-bus adapter (TTL, RS-485), or a USB-to-CAN adapter (slcan) | 3.1 |
| node | `paired` | Leader and follower arm stream poses to each other, no PC | 3.2, 5 |
| node | `wireless` | The PC's servo traffic (or CAN frames) over the air, through a Hub | 3.4, 3.5 |
| Hub | `bridge` | The PC's USB link to `wireless` nodes | 3.4 |
| Hub | `monitor` | Listens to a paired leader and follower and reports to the PC | 3.4 |
| Hub | `dongle`, `hotspot` | The PC's WiFi over the Hub's USB port | 3.6 |

```mermaid
flowchart LR
  PC["PC: lerobot, scservo_sdk, piper_sdk..."] ---|"USB frames (§3.4)"| HUB["Hub (bridge)"]
  HUB -.-|"ESP-NOW"| N1["node (wireless)"] --- BUS1["motor bus: TTL / RS-485 / CAN"]
  L["node (paired leader)"] -.-|"ESP-NOW poses 50 Hz"| F["node (paired follower)"]
  L --- ARM1["leader arm"]
  F --- ARM2["follower arm"]
  MON["Hub (monitor)"] -. listens .- L
```

## 1. What Cereb is for

Cereb carries a robot's motor bus over the air, so host software that drives servos over USB
works without the cable, and two arms can teleoperate each other directly. Design rules that
shape the rest:

- **Transparent where possible.** Wired and wireless modes relay the host's bytes (Feetech,
  Dynamixel, CAN frames) without interpreting them; lerobot, `scservo_sdk`, `dynamixel_sdk` and
  `piper_sdk` keep their own calibration and protocol. Only paired mode, which has no PC,
  speaks to the servos itself.
- **One image, settings decide.** The same firmware is node or Hub, in any mode; a web page
  sets it once (§6.5).
- **Lab bench, not a hostile network.** Configuration Mode's network is open and the radio isn't
  encrypted ([SECURITY.md](../SECURITY.md)).

## 2. Hardware

In [boards.md](boards.md): the carrier board's circuit (a 74AHC126 buffer for the half-duplex
TTL bus, an SP3485 for RS-485, an SN65HVD230 for CAN) and every supported board.

## 3. Modes

### 3.1 Wired (node)

A USB adapter for the motor bus; the radio is unused.

- **TTL and RS-485** (`firmware/src/mesh/node_mode.cpp`, `wired::`): bytes from USB go out on
  the bus as soon as they arrive. The bus driver's direction pin is the UART's hardware RTS line,
  so the UART itself turns the driver off after the last stop bit, and the receive gate opens
  right after. The reply goes back to USB in one write once the bus has been quiet for about
  3 characters (80 µs at 1 Mbaud): sent byte by byte, it reached the PC in several USB packets,
  which broke programs that read a reply field by field.
- **Boards with automatic direction** (the Waveshare HAT, Seeed's board) switch the bus
  themselves; the firmware just copies both ways.
- **Baud rate:** the motor bus runs at the saved baud rate. On native-USB boards (the C3s and
  C5s) the PC side has no real rate. On the HAT's CH343 USB-UART it does, so wired mode switches
  it to the motor baud rate, which is what lerobot and the SDKs open the port at.
- **CAN** (`transport/slcan*.{h,cpp}`): with the motor bus set to CAN, wired mode is an slcan
  (Lawicel) adapter: Linux's `slcand` or python-can's slcan interface talk to it unchanged
  ([guides/can.md](guides/can.md)). Cereb adds `?`, a JSON line of counters.
- **No status output:** USB is a pure byte pipe in this mode.

### 3.2 Paired (node)

A leader arm drives a follower arm, both on Cereb nodes, with no PC
(`mesh/paired_mesh.*`, `paired/`). Pairing itself is §5.

- **Arm:** SO-101 only (and a mock arm for development). Each node reads its arm's calibration
  from the servos' own EEPROM (Min/Max_Position_Limit, as `lerobot-calibrate` wrote it); nothing
  is stored on the board. A joint with the factory range 0..4095 counts as uncalibrated, except
  the wrist roll, which lerobot calibrates over the full turn.
- **Leader:** torque off on every servo; every 20 ms it reads the positions and broadcasts a
  pose: each joint in lerobot's normalized units (-100..100, gripper 0..100) as hundredths,
  so the two arms needn't have identical calibrations (`paired/arm_calibration.cpp` is a port
  of lerobot's `_normalize`/`_unnormalize`, checked against it by
  `host/tests/reference/compare_paired.py`).
- **Follower:** configures its servos as lerobot's `SOFollower.configure()` does (position mode,
  P 16 / I 0 / D 32, gripper current limits), takes its present position as the goal, turns torque
  on, and moves toward the leader at most 20 ticks per write (about 88°/s) until every joint has
  caught up; after that it writes each pose as it arrives. Every 20 ms it broadcasts feedback:
  per joint its position, signed load and signed speed.
- **Delivery:** poses and feedback are broadcast (no acknowledgement, no retries: a lost pose is
  replaced 20 ms later), one frame on the air at a time; a pose not newer than the last applied
  is dropped. Measured: about 0.5 ms from a pose's arrival to the servo write, 99.7% delivered
  on a quiet channel ([history/measurements.md](history/measurements.md)).
- **Link loss:** after 6 s without a packet from the peer, both sides unpair and look again.
  **The follower keeps holding its last position with torque on**; there is no automatic
  torque-off or stop.
- **Watching it:** a Hub in `monitor` mode captures the pair's packets without transmitting
  (§3.4), and `cereb-paired-monitor` shows them on the PC.

### 3.3 Configuration Mode and the dashboard

The only state with a web server (`system/web_gateway.*`, `system/dashboard_html.h`):

- **Network:** an open SoftAP, `Cereb-XXXX` (the last two MAC bytes), on the quietest 2.4 GHz
  channel other than 1, found by a scan at startup. No ESP-NOW runs.
- **Dashboard** at http://192.168.4.1, three tabs: **Setup** (role, mode, robot, bus, group,
  radio, Hub WiFi), **Tools** (motor-bus scan, one-servo test, RS-485 and CAN checks, PiPER watch,
  LED identify), **Device** (version, firmware update, diagnostics).
- **JSON API**, used by the dashboard and by scripts: `/api/settings` (GET; POST saves and
  reboots), `/api/info`, `/api/status`, `/api/reboot`, `/api/ota`, `/api/diagnostics`
  (+ `/clear`), `/api/coredump`, `/api/scan_bus`, `/api/servo`, `/api/rs485_selftest`,
  `/api/can_selftest`, `/api/can_listen`, `/api/piper`, `/api/led`
  ([guides/configuring.md](guides/configuring.md) documents them).
- **Leaving it:** Save (or Reboot) restarts into Run Mode; a board never saved always comes back
  here.

### 3.4 The Hub: bridge and monitor, and wireless nodes

**Registration** (`mesh/hub_mode.cpp`, `mesh/hub_client.*`, `mesh/node_registry.*`):

- A bridge Hub broadcasts ANNOUNCE (with its channel) every second. A `wireless` node hops
  channels until it hears one, moves to the Hub's channel, and sends REGISTER (device type,
  joint count, pinned role); the Hub answers REGISTER_ACK with a node index (0-7, stable for that
  Hub boot) and tells the PC.
- Both sides exchange heartbeats (§4.2): a node re-registers after 8 s without the Hub; the Hub
  forgets a node after 6 s of silence.

**Raw relay** (wireless mode, the common case):

```mermaid
sequenceDiagram
  participant App as lerobot / SDK
  participant B as cereb-wireless-bridge (PC)
  participant H as Hub
  participant N as node
  participant S as servos
  App->>B: instruction bytes (a pty per node)
  B->>H: USB frame 0x35 (node index, seq)
  H->>N: ESP-NOW RAW_RELAY (unicast)
  N->>S: half-duplex bus transaction
  S-->>N: status packet(s)
  N-->>H: RAW_RELAY reply (same seq)
  H-->>B: USB frame 0x35
  B-->>App: reply bytes
```

- **PC side** (`host/cereb/tools/wireless_serial_bridge.py`): one pseudo-terminal per node
  (`/tmp/cereb/<role>-<MAC>`), which the host program opens as its serial port. It splits the
  stream into instruction packets (Feetech, Dynamixel 1.0 and 2.0) and sends each as a request
  with a sequence number, retrying reads (15 ms per try, 3 tries) and one-off writes.
- **Hub:** a queue per node (6 deep), one unicast frame in flight per node; a newer goal write
  replaces a queued one, and reads go ahead of queued goal writes. A request for a node index
  the Hub doesn't have gets an immediate UNREACHABLE reply, and the PC bridge re-reads the node
  list.
- **Node:** runs the request on its bus (45 ms limit, returning as soon as the expected number of
  servo replies is in) and sends the reply back with the request's sequence number. Up to 241
  bytes either way; no fragmentation.
- **Streamed reads and broadcast goals** (built for crowded radio channels,
  [broadcast-streams.md](broadcast-streams.md)): when the PC sees the same read repeated, it
  *subscribes* the node to it (READ_SUBSCRIBE): the node repeats the read on its own bus and
  broadcasts each reply (READ_PUBLISH), and the PC answers the program from the freshest one.
  Repeated goal writes to the broadcast ID go out as GOAL_BROADCAST frames (no acknowledgement;
  the newest wins). The PC decides both; `--no-stream` and `--no-broadcast-writes` turn them off.
- **Telemetry:** each node's clock offset and round trip to the Hub (§4.2) are in its own
  `[status]` line; the Hub's `[status]` lines count its queues and drops.

**USB framing** (`transport/serial_framing.*`, `host/cereb/hub_serial.py`): frames are
`C3 EB | type | node index | length (2, LE) | payload | 16-bit sum (2, LE)`, no escaping; the
receiver resynchronizes on the magic bytes, and the firmware's log lines (`[...]`) travel between
frames. Radio message types pass through with their ESP-NOW type; PC-only types (ping, node list,
Hub info, congestion simulation, IP packets, USB-WiFi status) are listed in
[protocol.md](protocol.md).

**Monitor mode:** the Hub listens in promiscuous mode, extracts the ESP-NOW frames it hears,
and forwards them to the PC (node index 0xFF); it never transmits. With the channel on Auto it
hops until it hears the pair, then settles.

### 3.5 Wireless CAN

A node whose motor bus is CAN, in `wireless` mode, carries its CAN bus to the PC through a Hub
(`mesh/wireless_can.*`, `transport/can_batch.*`, `host/cereb/wireless_can.py`; design and
numbers in [wireless-can.md](wireless-can.md)). It registers as a CAN device, and the PC bridge
gives it an slcan pseudo-terminal, so `slcand` (SocketCAN) or python-can see an ordinary slcan
adapter. Frames travel in batches (CAN_FRAMES: a batch closes 1 ms after its first frame, up to
250 bytes), each direction numbered so gaps show; CAN_CONTROL opens, closes and queries the
channel and returns the node's counters. Tested with an AgileX PiPER and `piper_sdk`.

### 3.6 The Hub as the PC's WiFi

In `dongle` mode the Hub joins a WiFi network for the PC; in `hotspot` mode it runs one
(`net/usb_wifi.*`, `host/cereb/tools/usb_wifi.py`, [guides/usb-wifi.md](guides/usb-wifi.md)).
IPv4 packets travel in USB frames (type 0xE8) over a point-to-point link (Hub 10.77.0.1, PC
10.77.0.2, MTU 1400); the PC helper makes a tun (Linux) or utun (macOS) interface, routes and
NAT. On native-USB boards these modes use ESP-IDF's USB-Serial-JTAG driver directly instead of
Arduino's `Serial`, which lost most packets; about 4-6 Mbit/s each way.

## 4. Across modes

### 4.1 Torque feedback

Not built. Torque feedback turns the follower's load into torque limits on the leader's servos, so
the operator feels what the follower meets (lerobot's
`lerobot/teleoperators/torque_feedback.py`). The pieces are there: the follower's feedback already carries each joint's signed load at 50 Hz, and the
SO-101 arm can set per-joint torque limits (`PairedArm::setTorque()`). The planned design
computes the limits on the leader itself, with no PC ([roadmap.md](roadmap.md)).

An earlier PC-side version (`cereb-torque-bridge`, through a Hub) was removed on 2026-11-29: a
Hub only reaches `wireless` nodes, which aren't paired, so it never received the follower's
load or reached a leader.

### 4.2 Time sync

Every second, paired peers (and a node and its Hub, with HUB_HEARTBEAT, §4.2.3) exchange
heartbeats: T1 = the ping's send time, T2 = its arrival (taken in the receive callback), T3 = the
reply's send time, T4 = its arrival. Clock offset = ((T2 - T1) + (T3 - T4)) / 2; round trip =
(T4 - T1) - (T3 - T2). The arithmetic is unsigned 32-bit, so the microsecond counters may wrap.
Both appear in the `[status]` lines.

### 4.3 Radio

- **Band and channel:** 2.4 GHz channels 1-11, or 36/40/44/48 on 5 GHz (C5 boards, setting
  `wifi_band`). A Hub and a pinned paired leader **own** the channel: the one set, or on Auto the
  quietest found by a scan at boot. Everyone else hops until it hears its owner, then moves to the
  channel that owner advertises (§5, §3.4).
- **Rate:** ESP-NOW at 6 Mbps OFDM on both bands (`CEREB_ESPNOW_PHY_RATE`): about 0.35 ms on air
  for 250 bytes. 1 Mbps reaches farther but couldn't carry a CAN arm's traffic.
- **Groups:** every packet carries the sender's group number (0-255, a setting); boards drop
  packets of other groups in the receive callback, so separate setups can share a channel. It is
  not security.
- **Protocol version:** every packet carries `CEREB_PROTOCOL_VERSION`; boards ignore other
  versions, so all boards update together when it changes ([protocol.md](protocol.md)).

## 5. Pairing

(`mesh/paired_mesh.cpp`) An unpaired node broadcasts a beacon every 500 ms: its pinned role
(Leader, Follower or Auto), device type and channel.

- **Who leads:** a pinned leader always initiates; a pinned follower always waits; an Auto node
  takes the opposite of a pinned peer; between two Auto nodes the lower MAC leads. Two nodes
  pinned to the same role never pair (logged once).
- **Handshake:** the initiator sends BIND (unicast) every 500 ms; the other side becomes
  follower and answers CONFIRM, which makes the initiator leader. Without a CONFIRM within 3 s
  the initiator gives the peer up and beacons again.
- **Bound:** from then on each side accepts poses, feedback, heartbeats and torque commands only
  from its peer's MAC.
- **Link loss:** 6 s without a packet from the peer ends the pairing on both sides; each resets
  and beacons again, and a new pairing soft-starts the follower again (§3.2).
- **Groups** keep separate pairs apart (§4.3). Pair button, RSSI or web pairing from the spec
  weren't built: the pinned role plus the group are the pairing controls.

## 6. Firmware structure

### 6.1 Device types

`DeviceType` in `config.h` (the dashboard's **Robot**): `SO101_ARM` (6 Feetech STS3215),
`LEAP_HAND` (16 Dynamixel XL330/XC330), `OTHER` (any other robot: wired and wireless relay any
servo bus), `CAN_BUS` (a wireless CAN node, whatever arm is on it) and `MOCK` (no motors, paired
mode testing). The type sets defaults (joint count, baud rate: 4 Mbaud for the LEAP Hand), what a
node reports when it registers, and which dashboard Actions it offers; only paired mode drives the
arm itself, and it refuses `OTHER`.

### 6.2 Device profiles

`motor/device_profile.*` can load a JSON profile per device type from LittleFS
(`firmware/data/profiles/`); without one, `applyDeviceTypeDefaults()` fills in the defaults. Only
the mock profile exists, and the saved baud rate overrides the profile's.

### 6.3 Motor buses and protocols

- **Buses:** `motor/half_duplex_bus.*` (TTL and RS-485 transactions with the direction and
  receive gates), `motor/uart_bus.*` (which of the two the shared UART drives), `motor/can_bus.*`
  (the ESP32's TWAI controller). One motor bus at a time, the `motor_bus` setting.
- **Packets:** `motor/feetech_packet.*` and `motor/dynamixel_packet.*` build and parse
  instructions without hardware dependencies; native tests and the reference checks compare them
  byte for byte with `scservo_sdk` and `dynamixel_sdk`.
- **`MotorProtocol`** (`motor/motor_bus.h`) is the per-family interface (ping, position, torque,
  load) with Feetech, Dynamixel and mock implementations; the SO-101 arm (`paired/so101_arm.*`)
  and the Configuration Mode tools (`motor/bus_scan.*`, `motor/servo_tool.*`) talk to servos
  through the packet code directly.

### 6.4 Settings and identity

`system/settings_store.*`: one `CerebSettings` in NVS (namespace `cereb`): device role, node
mode, Hub mode, pinned role, device type, motor bus, baud rate, CAN bit rate, group, channel,
band, the Hub's WiFi credentials, and `configured` (false until the first save). The dashboard's
POST checks every value and refuses unknown names. A board's identity on the radio is its MAC;
its node index exists only per Hub boot.

### 6.5 One image: boot, roles and modes

**Boot** (`main.cpp`): load settings, then choose:

- **Configuration Mode** if the board was never saved, if `config` + Enter arrives on USB within
  2 s of reset, or if the BOOT (or PAIR) button is held at boot. In Run Mode a 3 s hold restarts
  into Configuration Mode. In Configuration Mode the button cycles the modes, and a long press
  saves that mode and starts Run Mode.
- Otherwise **Run Mode**: WiFi in station mode (for ESP-NOW only, never connected, power saving
  off), then the Hub mode or node mode set up for the saved settings.

**Loop:** everything runs in Arduino's `loop()`; the firmware starts no tasks of its own. Each
pass: OTA confirmation, diagnostics, then the active mode's update (dashboard, Hub, USB WiFi or
node), the button, the LED, and a `[status]` line every 2 s (except in wired mode).

**Concurrency:** the ESP-NOW receive and send callbacks run in the WiFi task, preempting
`loop()` on the single-core C3 and C5 and in parallel with it on the dual-core ESP32 (the HAT).
Callbacks only filter (protocol version, group) and copy packets into FreeRTOS queues (24 deep
in paired mode, 32 on the Hub); `loop()` handles them. Other cross-task paths are the CAN
driver's interrupt queue, lwIP's thread in the USB WiFi modes (a ring buffer `loop()` drains), and
a few counters and timestamps shared under critical sections. Rule: a timestamp written by
another task is read before the clock is, inside the same critical section.

### 6.6 Firmware identity and updates

- **Identity** (`include/build_info.h`): firmware version (`firmware/VERSION`), hardware version
  and board ID (the board header), protocol version, build time. Each image also embeds a
  marker, `CEREB-IMAGE;board=..;hw=..;fw=..;proto=..;`, so a tool can tell what a `.bin` is.
- **Updates** in Configuration Mode only: the dashboard or `cereb-ota` reads the marker and posts
  the image to `/api/ota`, and the board refuses one built for another board or hardware version
  (or its old ID, `board_id_old`, for a renamed board). The image goes into the other app slot.
- **Trial and rollback:** a new image boots on trial and is confirmed after 15 s of running; a
  reset before then boots the previous one.
- Releases: [guides/ota-and-releases.md](guides/ota-and-releases.md).

### 6.7 Boards

Each board is a header in `firmware/include/boards/` (pins, which buses it has, LED, buttons,
identity), picked by its PlatformIO env ([boards.md](boards.md) §6.7).

### 6.8 Diagnostics

`system/diagnostics.*` keeps, across resets: the reset reason and a count of unexpected ones
(crash, watchdog, brown-out), the last 4 KB of log (in RTC memory, saved to flash after a crash),
an event log in flash (boots, saves, updates, pairing, arm and CAN problems), and ESP-IDF's core
dump. The dashboard's Device tab downloads it all as one JSON file; `cereb-report` fetches it over
USB and decodes a crash with the image's ELF
([guides/troubleshooting.md](guides/troubleshooting.md)).

## 7. Bring-up

How each part was brought up and measured: [history/bring-up-notes.md](history/bring-up-notes.md)
and [history/measurements.md](history/measurements.md).

## 8. Code layout

Two rules hold everywhere: keep `loop()` non-blocking and never do serial I/O in an ESP-NOW
callback (§6.5).

| Where | What |
|---|---|
| `include/config.h` | board selection, constants, every radio packet and `MessageType` ([protocol.md](protocol.md)), the `DeviceType`/`MotorProtocolType` registries |
| `include/boards/` | one header per board (§6.7) |
| `src/main.cpp` | boot, Configuration or Run Mode, the loop (§6.5) |
| `src/system/` | settings, dashboard and `/api`, OTA, diagnostics, the button |
| `src/mesh/` | ESP-NOW: paired mode, Hub client, node and Hub modes, node registry, wireless CAN, radio channel |
| `src/motor/` | buses (TTL/RS-485, CAN), Feetech and Dynamixel packets and protocols, profiles, Configuration Mode bus tools |
| `src/paired/` | the SO-101 leader/follower and lerobot normalization |
| `src/transport/` | Hub-PC USB framing, slcan, CAN batches |
| `src/net/` | the Hub's USB WiFi modes |
| `test/native/` | unit tests on the PC (`run_native.sh`) |

## Not built, or not wired up

Kept visible so nobody builds on them by mistake:

- No wireless stop: a stop for every node at once (a button, the phone or the PC) and a motor
  guard are planned ([roadmap.md](roadmap.md), "Wireless stop and motor guard"); the stop's
  message number, 0xFF, is kept free ([protocol.md](protocol.md)).
- Torque feedback (§4.1).
- Paired mode for the LEAP Hand, and paired mode with a CAN follower ([roadmap.md](roadmap.md)).
