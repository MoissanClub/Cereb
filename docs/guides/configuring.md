# Configuring a board (Configuration AP Mode → Run Mode)

A freshly-flashed board hosts its own SoftAP (`Cereb-XXXX`, named from its MAC) and a web
dashboard, since it hasn't been configured yet. The dashboard's first field is **device role**
(Node or Hub) — everything else shown depends on that choice:

- **Node**: arm type, pairing role, and **operating mode** (§6.5) — `paired` (direct
  Leader/Follower link, no Hub needed, the original default behavior), `wireless` (opaque
  motor-bus relay tunneled through a Hub), `wired` (the same relay over a literal USB cable, no
  ESP-NOW at all).
- **Hub**: operating mode — `bridge` (registers nodes, relays torque-limit/raw-relay traffic,
  reports status telemetry — the original, only Hub behavior), `monitor` (passive, listens to
  node-to-node traffic via WiFi promiscuous mode, never transmits anything), or the PC's own
  WiFi: `dongle` (joins a WiFi network) or `hotspot` (runs one); see [usb-wifi.md](usb-wifi.md).

Node mode and Hub mode aren't independent — `wireless` nodes need a `bridge` Hub, a `paired`
pair pairs with a `monitor` Hub (or none at all), and `wired` needs no Hub at all.
See architecture.md §6.5's mode-pairing table for the full reasoning; the dashboard's hint under
the selected mode says which Hub mode it pairs with.

## The dashboard

Join the board's `Cereb-XXXX` WiFi and open http://192.168.4.1/. It's made for a phone as well as
a desktop browser, and follows the device's light or dark setting. The header names the board as
saved (Node or Hub, the last four hex digits of its MAC); the dot turns grey when the board
stops answering. Three tabs:

- **Setup:** role (Node/Hub) and mode, then only the fields that mode uses: arm role, arm type,
  motor bus, baud rate or CAN bit rate. **Radio** (group, WiFi band,
  channel) is folded; its line shows the current values. **Save & reboot** at the bottom
  appears once something changed; with no changes it reads **Reboot**, which restarts into Run
  Mode with the settings as they are. A board never saved before shows **Save & reboot** even
  unchanged: it only leaves Configuration Mode once saved.
- **Tools:** for a node, the motor-bus tools for the bus picked on Setup: **Scan bus** (TTL or
  RS-485) with **Test** for each servo found, the RS-485 self-test, or CAN **Listen**,
  **Self-test** and **Watch PiPER**. **Identify** drives the
  LED on any board that has one.
- **Device:** firmware, board, chip, MAC and running slot, and the firmware update (OTA).

The page only uses the JSON API below (`/api/settings` and the others), which scripts can call
directly. To work on the page itself without a board: `python3 tools/dashboard_preview.py`
serves it with a fake API at http://localhost:8080/.

1. Connect a PC WiFi adapter to that board's `Cereb-XXXX` network.
2. Configure it. For a `paired` node (the common case, two nodes paired directly):
   ```bash
   curl -X POST -H "Content-Type: application/json" \
     http://192.168.4.1/api/settings \
     -d '{"device_role":"NODE","device_type":"MOCK","node_mode":"PAIRED","role_pinned":"AUTO"}'
   ```
   `device_role`: `NODE` or `HUB`.
   `device_type` (Node only): `MOCK` (Phase 1, no real motors), `SO101_ARM`, or `LEAP_HAND`.
   `node_mode` (Node only): `PAIRED`, `WIRELESS` or `WIRED` (§6.5). A board saved in the
   removed `CONTROLLER` mode starts as `PAIRED`.
   `role_pinned` (Node, `paired` mode only): `AUTO` (negotiate via pairing, recommended for two
   nodes), `LEADER`, or `FOLLOWER` (pin explicitly — needed for 3+ nodes, e.g. bimanual, where
   auto-negotiation's MAC-comparison stand-in doesn't generalize past a single pair).
   `hub_mode` (Hub only): `BRIDGE` or `MONITOR`.
   `group` (Node and Hub): 0-255, default 0 — see "Groups" below.
   `motor_bus` (Node only): `TTL` (default), `CAN` or `RS485`. The dashboard offers only the
   buses the board has, so this setting only appears on the v2 carriers. `RS485` runs every
   node mode, exactly as `TTL` does, through the board's SP3485 (Dynamixel -R, Pro and P-series
   servos). `CAN` is accepted only with `node_mode` `WIRED` for now. In wired CAN mode the USB
   port speaks slcan: `slcand` on Linux makes it a SocketCAN interface, and python-can's
   `slcan` interface opens it on any OS (docs/roadmap.md, phase 1). The channel starts closed,
   at `can_bitrate`, until the host opens it.
   `can_bitrate` (`CAN` only): 100000, 125000, 250000, 500000, 800000 or 1000000 (default,
   what CAN arms use). `baud_rate` applies to the TTL and RS-485 buses.
   Which settings each node mode uses (the dashboard shows only these):
   | mode | arm type | role | group | baud |
   |---|---|---|---|---|
   | paired | yes (SO-101; Mock) | yes | yes | yes |
   | wireless | no (label in the node list) | only names the PC link (`leader-XXXX`) | yes | yes |
   | wired | no | no | no (no radio) | yes |
   Names are exact and upper-case. A field left out takes its default; a name the board doesn't
   know (`SO101`, `hub`) is refused with HTTP 400 naming the field and its allowed values, and
   nothing is saved.
3. The board saves this and reboots. On this and every subsequent boot, it now enters **Run
   Mode** instead: no SoftAP, no web dashboard, ESP-NOW only. This is also what removes a real
   bug found in §4.2.2 of the spec — a WebServer running continuously can stall ESP-NOW
   processing on this single-core chip badly enough to look like a dropped connection.
4. Repeat for every other board.

**To get back into Configuration Mode** on an already-configured node (e.g. to change its
settings) without erasing flash: watch its serial output right after a reset —

```bash
pio device monitor --port /dev/ttyACM0
# or: python3 -c "import serial; s=serial.Serial('/dev/ttyACM0', 115200); print(s.read(500))"
```

— and within 2 seconds of the prompt `type 'config' + Enter to re-enter Configuration AP
Mode...`, type `config` and press Enter. This only affects the current boot, not NVS; save
settings again via the dashboard to make a Configuration Mode stay persist.

**Or, without a serial connection:** hold the board's **BOOT** button. During that same
2-second boot window it has the same effect as typing `config` + Enter. From a running Run
Mode node, holding BOOT for 3 seconds reboots it straight back into Configuration Mode, no
serial connection or button timing coordination with boot needed — see history/bring-up-notes.md §3.4.1
for why this is safe to do (GPIO9 is also a boot-mode strapping pin, so it matters *when* it's
read). On a XIAO ESP32-C5, PAIR (carrier) and the XIAO's own BOOT button both work; the
hazard there is holding BOOT (GPIO28) across a reset.

**LED:** the board's single firmware-controllable LED shows which mode/state a node is in:
solid on = Configuration AP Mode, slow blink = Run Mode (unpaired), fast blink = Run Mode
(paired) — confirmed on hardware, on all three bench units. Run Mode starts with the mode's
blink code (1-4 blinks, "Choosing the run mode with the BOOT button" below). If it still looks wrong, make sure
you have the latest firmware: see history/bring-up-notes.md §3.4.1 for three real, compounding bugs this
tripped during bring-up — Arduino-ESP32's `LED_BUILTIN` wrongly assumes GPIO8 is a WS2812 RGB
LED needing a special driver (it's actually a plain GPIO LED on these "ESP32-C3 SuperMini"
boards; fixed via `config.h`'s `PIN_STATUS_LED` instead of `LED_BUILTIN`), plus these boards'
LED being wired active-LOW (`LOW` lights it), the reverse of the original assumption.

The Hub has the same kind of indicator: solid on while waiting for the first node to register,
fast blink (same rate as a paired node) once at least one node is registered. If it stays
blinking after every node has actually disconnected, make sure you have the latest Hub
firmware too — see history/bring-up-notes.md §3.4.1 for a real bug this tripped (the Hub's node registry
never forgot a node once registered, so the LED and ANNOUNCE throttling could both stay stuck
thinking a node was still there after it was gone).

## Groups: several sets of boards side by side

Every board has a **group** number (0-255, default 0; the dashboard's Group field, or `group`
in the settings JSON above). Each packet a board sends carries it, and a board ignores every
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

Watch a board's own serial output (`pio device monitor --port /dev/ttyACM0`, or any serial
terminal at 115200 baud): in Run Mode it prints a status line every 2 seconds, for example

```
[status] group 0, paired leader: poses sent 1520, feedback received 1519, arm errors 0, rx queue drops 0, round_trip_us=2138
[status] group 0, unpaired, beaconing... (other-group packets 12)
[status] group 0, wireless, hub=registered, hub_clock_offset_us=..., hub_round_trip_us=...
[status] hub, group 0, mode=monitor, active=1, other-group packets 0
```

- `group` — this board's group; `other-group packets` — packets heard from other groups and
  ignored (see "Groups" above).
- `paired leader`/`paired follower` — paired; poses and feedback should both climb at 50/s.
- `round_trip_us` — node-to-node ESP-NOW latency (§4.2).
- `hub=registered` — a wireless node found its group's bridge Hub.

Wired mode prints no status line, since its serial port carries the motor bus.

From the PC, with a WiFi adapter connected to either node's dashboard (Configuration Mode) or
the Hub's serial port (Run Mode), confirm telemetry is flowing — see [history/measurements.md](../history/measurements.md)
for the exact commands, which double as functional checks.

## Scanning the motor bus

The **Scan bus** button (Tools tab, nodes only) finds what is on the board's motor bus. It
pings every ID (0-252) in Feetech/Dynamixel 1.0 format at 1M, 500k, 115,200 and 57,600 baud,
and in Dynamixel 2.0 format at 4M, 3M, 2M, 1M and 57,600 baud, about 4 s in all. It sends only
pings and reads: nothing moves and torque is left as it is. It scans the bus the form's
**Motor bus** shows, TTL or RS-485, without saving first. Typing `scan` + Enter on USB serial
in Configuration Mode does the same on the saved bus and prints the result.

For each servo it reports the protocol, baud rate, ID, model number (and its name when known,
e.g. `STS3215` = 777, `XC330-M288` = 1240) and present input voltage. When the bus looks like
one of the supported robots -- 6 Feetech servos at IDs 1-6 (SO-101) or 16 Dynamixels (LEAP
Hand), all at one baud rate -- it suggests that arm type and baud rate; **Use these settings**
fills them in, and Save & Reboot keeps them. It cannot tell a leader arm from a follower, or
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
- **Decoding:** as piper_sdk 0.6.2 (`motor/piper_watch.cpp` lists the IDs and units).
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

In Configuration Mode the BOOT button picks the run mode without the dashboard. On the v2
carriers this is SW1 "PAIR" (D9). On a XIAO ESP32-C5 the XIAO's own BOOT button works the same
as PAIR, with or without the carrier. Press it only once the board is running: held during a
reset (or while plugging in), it puts the C5 into download mode instead.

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
Only the mode changes; arm type, baud rate, role and group stay as saved on
the dashboard. A board never configured refuses to save ("set the arm type on the dashboard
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
minutes, `docs/history/measurements.md`).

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
  `CEREB_ESPNOW_PHY_RATE_5G` in `config.h`). Range is shorter on 5 GHz; the band is usually
  much quieter.
- Configuration Mode's dashboard network stays on 2.4 GHz whatever the band is set to, so any
  phone or laptop can join it. Its channel scan covers 2.4 GHz only.
  - **Timing on a C5:** about 5 s from reset to `Cereb-XXXX`; about 8 s from a 3 s BOOT hold
    in Run Mode.
  - **Before 2026-10-30:** the C5 also scanned 5 GHz, ran past the scan timeout twice, and took
    26 s.
- The boot log shows the band (`[radio] band 5 GHz`); status lines show the channel.
