# Cereb: the original specification

> **Historical.** This is the design spec Cereb was built from, kept with its section numbers
> (code comments cite them). Much of it was never built or has changed:
> the current design is [architecture.md](../architecture.md), which keeps the same numbers for
> the same topics.

> **The Open-Source Cerebellum (小脑) for Robotic Arms & Hands**

The design as it stands: roles and modes, the Hub, torque feedback, time sync, pairing, the
device profile system, one firmware image, OTA. Section numbers (§3.4, §6.5, ...) are the ones
code comments cite. Packet formats are in [protocol.md](../protocol.md), boards and wiring in
[boards.md](../boards.md); how each part was brought up and measured is in
[history/](bring-up-notes.md). Where a section below says "see §3.4.1" or another
section that isn't here, look in the history notes, which keep the spec's section numbers.

## At a glance: the design today

Much of the text below is the original spec, written before parts of it were built, and it keeps
some of that era's wording ("Mode 1/2/3", "Phase 1", the WiFi/HTTP PC link). What is actually
built:

- **One firmware image** for every board (§6.5). A board's **device role** is Node or Hub, and
  within it an **operating mode**: Node `paired`, `wireless` or `wired`; Hub
  `bridge` or `monitor`. Set in **Configuration AP Mode** (the board's own SoftAP and dashboard,
  one boot at a time); otherwise the board is in **Run Mode**: ESP-NOW only, no WiFi network,
  no web server.
- **Paired** (§3.2, §5): a pinned Leader and Follower pair directly over ESP-NOW and stream
  lerobot-normalized poses and feedback at 50Hz. No PC or Hub needed; a `monitor` Hub can
  watch.
- **Hub** (§3.4): the PC's USB-serial link to nodes. `bridge` registers `wireless` nodes and
  relays raw motor-bus bytes, so lerobot and the servo SDKs work unchanged
  (`cereb-wireless-bridge`), plus status telemetry and torque limits (§4.1).
- **Wired** (§3.1): USB-to-servo-bus passthrough.
- **Groups**: every packet carries a group number; boards ignore other groups
  ([protocol.md](../protocol.md), protocol 4).
- **OTA and versions** (§6.6), **supported boards** ([boards.md](../boards.md), §6.7).
- The WiFi/HTTP PC↔arm link and UDP transport described in §3.2/§3.3 are no longer used in
  Run Mode; the dashboard exists only in Configuration Mode.

## 1. Project Overview & Vision

**Cereb** is an open-source, ultra-low-cost, miniature smart motor controller and wireless teleoperation node based on the **ESP32-C3 mini** and **SN74AHC126N** (or 74HC126N) tri-state buffer.

Just as the biological cerebellum (小脑) coordinates reflex loops, motor timing, and proprioception (limb self-awareness) beneath the conscious cerebrum (大脑 / host PC), **Cereb** transforms standard daisy-chained actuators into an intelligent, self-calibrating, low-latency physical limb.

Cereb serves as a modern, wireless replacement for bulky, single-purpose USB dongles (e.g., ROBOTIS U2D2, Feetech FE-URT-1) and operates interchangeably across:
* **ROBOTIS Dynamixel XL330 / XC330 servos** (used in the LEAP Hand)
* **Feetech STS3215 servos** (used in the LeRobot SO-100 / SO-101 robotic arms)

### Key Architectural Pillars
1. **Drop-in USB Passthrough (Mode 1):** Functions as a transparent USB CDC-ACM to half-duplex UART serial bridge. Existing Python host software (`dynamixel_sdk`, `leap_hand`, `lerobot`) controls the motors over USB without altering a single line of host code.
2. **Ultra-Low-Latency Wireless Teleoperation (Mode 2):**
   - **Standalone SoftAP Hotspot:** The primary arm acts as an autonomous Wi-Fi Access Point (no external router, internet, or local network infrastructure needed).
   - **Low-Latency Transport:** Real-time motor streaming via raw UDP sockets ($<5\text{ ms}$ for PC-to-Arm) and concurrent **ESP-NOW** ($1.0\text{--}2.0\text{ ms}$ for direct Arm-to-Arm teleoperation).
3. **Standalone Intelligent Edge Controller (Mode 3):**
   - Local kinematic/calibration storage in Flash (NVS / LittleFS): zero offsets, angle limits, joint inversions, and persistent device IDs.
   - Embedded web dashboard served from the SoftAP for live joint zeroing and telemetry inspection.
   - **HTTP-to-ESP-NOW Gateway:** Enables full web-based configuration of pure ESP-NOW follower arms through the leader arm's web server.
   - **Dynamic Runtime Pairing:** Bind arbitrary leader and follower arms via Web UI selection or a physical hardware push-button.

---

## 3. Firmware Functional Specification

### 3.1 Mode 1: Transparent USB CDC Bridge
* **Enumeration:** Native USB CDC-ACM device with customizable VID/PID and string descriptor: `"Cereb Motor Bridge"`.
* **Throughput:** Supports sustained 1,000,000 bps and 4,000,000 bps without frame dropping.
* **Direction Switching** (implemented as `wired` Node mode, §6.5; `node_mode.cpp`):
  * `DIR` (74AHC126 1OE) is bound to UART1's RTS line via `UART_MODE_RS485_HALF_DUPLEX`, so the
    UART/driver raises it for each transmission and drops it when transmission finishes.
  * `RX_ENABLE` (2OE) is driven complementary to `DIR` by GPIO: low while the host's bytes are
    written, high as soon as the burst is drained and `Serial1.flush()` returns. The RX gate
    being off during transmission removes the self-echo at the hardware level (§2.3), so there
    is no echo-discard logic anywhere.
  * Validated with a full SO-101 after the wiring fix (§7 Phase 2): 0 failures in 12,000
    sync_reads and single-ID reads. A software-DIR variant (busy-polling the UART idle flag) was
    tried and passed the same tests, but RS485 mode was kept since it works on hardware.
    `HalfDuplexBus` still uses software DIR (§6.5).
  * `PIN_MOTOR_BUS_RX` has an internal pull-up, since it floats whenever the RX gate is off.
* **Compatibility:** Validated on hardware with a real STS3215 / full SO-101 arm (Feetech, via
  `scservo_sdk` and the Feetech debug GUI) and a full 16-servo LEAP Hand (Dynamixel Protocol
  2.0 at 4 Mbps, via `dynamixel_sdk`) — see §7 Phase 2.

### 3.2 Mode 2: Wireless Teleoperation Engine
* **Network Topology (Decision, revised):** **Both units always host their own SoftAP**,
  symmetrically, regardless of Leader/Follower role — there is no role-conditional AP logic at
  all. The PC connects to whichever unit's AP it likes; the *other* unit is reached as a relay
  over the ESP-NOW link that already has to exist for the paired pose stream. This replaces an
  earlier "Leader always hosts the AP" design: that design required main.cpp to bring up the AP
  conditionally only once pairing resolved a role, a transition that was never validated and
  added a dependency between the network layer and the pairing state machine that doesn't
  otherwise exist anywhere else in the firmware. The symmetric design removes that dependency
  entirely, keeps `web_gateway.cpp`/`main.cpp` identical on both units, and costs only one
  thing in return: any PC-addressed command meant for a specific role (e.g.
  `TorqueLimitCommandPacket`, which must always reach the Leader) now needs a generic
  ESP-NOW-based relay in *either* direction, not a fixed one, since the PC might be attached to
  either unit. The Leader→Follower pose stream was already pure ESP-NOW independent of AP
  choice, so that path is unaffected either way. See §4.1 for how this shapes the
  torque-feedback data flow, and §6.4 for how each unit's identity (MAC, arm type, pinned role)
  is surfaced and configured through this same always-on AP.
* **Access Point Configuration (SoftAP, hosted by every unit):**
  * SSID: `Cereb-[Last2MAC]` (e.g. `Cereb-42DC`), derived from that unit's own MAC regardless
    of role — there is no "Leader" in the SSID since either unit might end up Leader or
    Follower, and the SSID has to be stable before pairing even happens.
  * WPA2 Pre-Shared Key or Open.
  * Fixed channel: Channel 1 (required for synchronized ESP-NOW coexistence).
  * Static Gateway: `192.168.4.1`, DHCP pool `192.168.4.2` – `192.168.4.10`.
* **PC-to-Arm Wireless Communication:**
  * Transport: **Raw UDP** on port `8888` (or the dashboard's HTTP API in Phase 1), to
    whichever unit the PC is WiFi-attached to. `TorqueLimitCommandPacket` (§4.1) is always
    addressed to the Leader logically; if the PC happens to be attached to the Follower
    instead, that unit relays it to the Leader over ESP-NOW rather than rejecting it — the PC
    doesn't need to know or care which physical unit is which role before connecting.
    **Implemented and bench-validated** (§4.1.1): `web_gateway.cpp`'s
    `handleTorqueLimitPost()` applies locally on a Leader, or calls
    `PairedMesh::relayTorqueLimitToPeer()` otherwise; `host/bridge.py` (since removed; the Hub path, `cereb-torque-bridge`, replaced it) connects to either
    unit transparently.
  * Round-trip packet latency: $<5\text{ ms}$ for a direct hop, plus one ESP-NOW hop
    ($1.0\text{--}2.0\text{ ms}$, see below) when relayed.
* **Arm-to-Arm Teleoperation (ESP-NOW):**
  * Direct MAC-layer vendor-specific action frames.
  * Round-trip latency: $1.0\text{--}2.0\text{ ms}$.
  * Hardware ACK verification with automatic 1-retry fallback.

### 3.3 Mode 3: Standalone Intelligence & Web Configuration
* **Calibration Scope (Decision):** Cereb's own NVS calibration (zero offsets, limits, inversion) only ever applies in **Mode 2/3**, when Cereb itself is the one generating motor commands (paired mode, standalone operation). **Mode 1 USB passthrough never consults or rewrites it** — passthrough bytes stay fully transparent, and the host SDK's own calibration (e.g. `lerobot`'s, or a `Homing_Offset`-register-based scheme) remains the sole source of truth exactly as it is today with a plain U2D2/FE-URT-1 dongle. This keeps the two calibration stores from ever disagreeing about which is authoritative.
* **NVS / LittleFS Storage Structure:**
  * `device_meta.json`: Arm name, role (`LEADER` / `FOLLOWER`), active device profile reference (see §6.2), target peer MAC.
  * `calibration.json`: Per-joint zero offset, min/max angle limits, inversion flags, torque limits — applies under Mode 2/3 only, per above.
* **Embedded Web Server (hosted on every unit — superseded by §3.2's revised symmetric-AP
  decision: there is no single "the Leader's" AP anymore, each unit always hosts its own, and
  §3.4 below further narrows *when* it's up at all):**
  * Endpoints (as actually implemented; see §6.4 for the settings ones, §4.1.1 for status's
    `load`/`speed`/`has_feedback` fields):
    * `GET /`: Responsive Single-Page Application (HTML5/Vanilla JS, embedded in the firmware).
    * `GET /api/status`: JSON report of role, pairing state, clock offset, round-trip latency,
      MAC/peer MAC, joint positions, and load/speed telemetry.
    * `GET`/`POST /api/settings`: Reads/writes the pinned role + arm type (§6.4), NVS-backed.
    * `POST /api/torque_limit`: Applies (if Leader) or relays-to-peer (if not) an
      already-computed torque limit (§4.1.1).
  * `POST /api/calibrate`, `GET /api/devices`, `POST /api/pair` from the original spec draft
    are not yet implemented — calibration and the real button/RSSI/Web-UI pairing flow remain
    follow-up work (§5's pinned-role mechanism is today's pairing-trigger stand-in instead).
* **HTTP-to-ESP-NOW Gateway Protocol:** `/api/torque_limit`'s relay-if-not-Leader behavior
  (§4.1.1) is the one example of this pattern implemented so far. A general
  `MSG_SET_CALIBRATION`/`MSG_GET_CALIBRATION` gateway for arbitrary calibration reads/writes,
  as originally drafted here, is not yet built.

### 3.4 Mode 4: ESP-NOW Hub Bridge (replaces the WiFi/HTTP PC↔arm link)

**Status: implemented and bench-validated** on three ESP32-C3 boards (two nodes + a Hub) --
registration, telemetry relay, and command relay all confirmed working; see §3.4.1. The design
below is as originally reviewed; §3.4.1 covers what building it actually resolved or changed.
**Superseded by §6.5 (V2 architecture):** the Hub was originally its own separate PlatformIO
project (`hub_firmware/`); it has since been merged into one firmware image with the node
firmware, with device role (Node/Hub) selected via Configuration AP Mode instead of which
project got flashed. Everything below about the Hub's *behavior* (registration, relay,
telemetry) is unchanged and still accurate -- only the build/flash structure changed.

**Motivation.** §4.2.2's bench measurements found two real problems with the WiFi/HTTP link
Mode 2 uses for the Host PC: latency that's wildly variable (20ms typical, but with frequent
outliers into the hundreds of milliseconds and occasional multi-second stalls), and a sharper
one — polling a unit's HTTP server can block that *same unit's* `loop()` long enough to stall
its own arm-to-arm heartbeat processing, since `WebServer::handleClient()` runs synchronously
and the ESP32-C3 has no second core to put it on. A third ESP32-C3, acting purely as a
USB↔ESP-NOW bridge with no HTTP server at all, sidesteps both problems at once.

**Topology.**
```
   PC  --(USB CDC serial)--  Hub  --(ESP-NOW)--  Arm A (Leader)
                                  --(ESP-NOW)--  Arm B (Follower)
```
with the existing direct Leader↔Follower ESP-NOW link (§3.2, §5) continuing to exist
*alongside* the Hub↔Arm links, unchanged.

**What does NOT change: arm-to-arm pose streaming stays direct.** The Hub is not in the pose
streaming path. `PairedPosePacket` continues to flow Leader→Follower over the direct ESP-NOW
pairing exactly as implemented today, independent of the Hub, the PC, or anything going wrong
with either. This is a deliberate choice, not an oversight: today, a Follower keeps tracking
the Leader in real time even if the Host PC's process stalls or hangs, because the PC isn't in
that path at all. Routing pose through a Hub-and-PC round trip instead (PC reads the Leader's
position, PC writes the Follower's goal, every tick — the pattern `lerobot`'s existing wired
teleoperator/robot classes already use for USB-wired arms) would make the physical motion of
the robot depend on a general-purpose PC's software loop being responsive. That's a real
robustness regression for something that currently has none, so it's explicitly out of scope
for the Hub. The Hub is strictly for the *auxiliary* channel: telemetry, torque-limit commands,
configuration, and (later, Phase 2) raw motor-bus pass-through — never the safety-relevant
paired-mode motion path.

**What the Hub carries instead:**
* The Host-PC-centric torque-feedback loop (§4.1), today riding WiFi/HTTP
  (`GET /api/status`'s `load`/`speed`, `POST /api/torque_limit`) — the Hub replaces that
  transport, not that protocol. `bridge.py`'s (since removed) logic (poll load, compute via
  `map_load_to_torque_limit()`, send back a limit) is unchanged; only how it reaches an arm
  changes, from HTTP-over-WiFi to framed-messages-over-USB-serial-via-Hub.
* Longer term (Phase 2, once a real `MotorProtocol` exists): a wireless generalization of
  Mode 1's transparent USB bridge (§3.1) — raw motor-bus frames relayed PC↔Hub↔Arm↔(real
  UART bus), so existing host-side motor-bus libraries (`dynamixel_sdk`-, Feetech-SDK-style
  code that just opens a serial port and speaks the wire protocol directly) work against a
  wirelessly-connected arm with **no Cereb-specific host code at all** — not even
  `bridge.py`. This is the literal reading of "replace the original USB cables, without
  changing the PC side code," and is why the Hub is specified as a generic bridge rather than
  something narrowly built for torque-feedback traffic alone. Not implemented in Phase 1
  (there's no real motor bus to bridge to yet, same blocker as the rest of Phase 2), but the
  Hub's design shouldn't need to change to support it later.

**Arm lifecycle changes (per-arm firmware, both Leader and Follower units):**
1. **Configuration AP Mode** — unchanged from today: on first boot (or whenever NVS settings
   are cleared/absent), the arm hosts its SoftAP + dashboard exactly as §6.4 already
   implements, so arm type and pinned role can be set the same way they are now.
2. Once settings are saved (`POST /api/settings`, as today), the arm reboots into **Run
   Mode**: no SoftAP, no `WebServer`, ESP-NOW only. This is the new part — today's firmware
   always brings up the AP regardless of configuration state; Run Mode is a second boot path
   that skips it entirely, which is also what removes the WebServer-blocks-loop risk for
   normal operation (there's no WebServer running to block anything with).
3. In Run Mode, the arm maintains **two independent ESP-NOW relationships simultaneously**:
   its existing leader-follower pairing (Leader↔Follower, §5, completely unchanged), and a new,
   separate registration with the Hub (below). `paired_mesh.cpp`'s current design assumes
   exactly one peer; this needs a second, parallel peer slot for the Hub relationship, kept
   deliberately independent so a Hub outage can't affect leader-follower pairing state or vice
   versa.
4. A way to re-enter Configuration AP Mode on demand (not just "whenever NVS is empty") is
   needed for practical re-configuration without a serial connection. **Resolved and
   implemented** (§3.4.1): the ESP32-C3 "BOOT" button (GPIO9), both as an alternative way to
   trigger the existing boot-time escape hatch and as a long-press-from-Run-Mode trigger —
   see §3.4.1 for the mechanism and why GPIO9 specifically needs care.

**Hub↔Arm registration (new, distinct from Leader/Follower pairing).** The Hub is neither
Leader nor Follower — it's a third kind of relationship an arm has no existing concept for.
Needs: the Hub periodically broadcasting a lightweight announce message; any unpaired-with-hub
Run Mode arm that hears it registering back with its own MAC/device_type/joint_count so the
Hub knows how to address it and what to present to the PC for it. New message types, not yet
assigned in §4's enum. Should reuse the existing `PacketHeader`/versioning convention rather
than inventing a separate scheme.

**Hub↔PC framing (new).** Unlike ESP-NOW, USB-serial is a raw byte stream with no built-in
message boundaries — the Hub needs its own framing (length-prefixed, arm-ID-tagged at minimum)
distinct from anything ESP-NOW itself provides. Exact format is an implementation-time
decision, not fixed here.

**Resolved: single CDC port only.** Confirmed against Espressif's own ESP-IDF documentation:
*"The USB Serial/JTAG Controller is a fixed-function USB device that is implemented entirely
in hardware... in contrast to the USB OTG controllers in some ESP chips that can be configured
to perform the function of multiple types of USB devices."* The C3 cannot present multiple
independent CDC-ACM ports, full stop — that flexibility exists only on USB-OTG parts (S2/S3)
via TinyUSB. This settles the framing question too: the Hub *must* multiplex every arm over
one physical serial stream, so "no PC-side code changes" can only ever mean "no changes beyond
speaking this framing protocol," not "looks like N independent wired serial ports." §3.4.1
below is the framing that was actually built as a result.

**Latency estimate (superseded by bench measurements — see §3.4.1):**
* PC↔Hub (USB CDC serial): ~2–5ms round trip — USB Full-Speed CDC-ACM's ~1ms polling interval
  plus OS/driver overhead, no WiFi retry/backoff involved, so both lower and far less variable
  than the measured WiFi/HTTP numbers.
* Hub↔Arm (ESP-NOW): ~2.0–2.5ms round trip, reusing §4.2.2's actual measured arm-to-arm
  figure, on the assumption the Hub's firmware is a lean read-and-forward loop with nothing
  blocking in it (no WebServer — the thing that caused the 2-second stalls in §4.2.2).
* PC-mediated "arm-to-arm" (i.e., the `lerobot`-style pattern of the PC reading the Leader and
  writing the Follower through the Hub, as a *user option*, not as a replacement for the
  direct link above): roughly 6–12ms round trip from summing the two hops twice, plus whatever
  the PC's own control-loop period adds on top. This path is deliberately not the one Cereb's
  own Mode 2 paired mode relies on (see "what does NOT change" above) — it's listed only because
  it's what a host using the wireless Mode 1 pass-through directly, `lerobot`-style, would
  experience if it chose to drive both nodes that way instead of using Cereb's own direct link.

**Bimanual extension.** A single Hub registering more arms (2 Leaders + 2 Followers) stays
well within ESP-NOW's peer-table limit (~20), over the same one USB cable — contrasted with
the symmetric-AP design (§3.2), where N arms would need N WiFi associations from the PC (N USB
WiFi adapters, in practice, since a PC's onboard adapter is already used for its own network).
This is the main structural reason the Hub is worth building beyond just fixing §4.2.2's
latency numbers.

**Tradeoff being accepted.** The Hub becomes a new single point of failure for the auxiliary
channel — if it's down, torque-feedback and (later) pass-through access to both nodes is down
too, where today each arm's own AP failing only takes that one arm's HTTP access down. This
is accepted because the channel that actually matters for safety (arm-to-arm pose streaming)
was deliberately kept off the Hub entirely, per "what does NOT change" above.

### 4.1 Torque Feedback to the Leader

`PairedFeedbackPacket` and `TorqueLimitCommandPacket` reserve wire-protocol space for
haptic/stall feedback during Mode 2 teleoperation, mirroring the mechanism already working in
`lerobot/src/lerobot/teleoperators/torque_feedback.py` and `so_leader.py`/`so_follower.py` —
**with the host PC kept as the compute brain**, exactly as it is in `lerobot` today. Neither
arm's firmware does any torque-limit math; Cereb is just the wireless transport in this path.

* The **follower** reads `Present_Load` (signed-magnitude, 0–1000 native range on Feetech;
  Dynamixel's `Present_Current` would need firmware-side rescaling to the same range) and
  `Present_Velocity` per motor, and reports them to the **host PC** as `PairedFeedbackPacket`.
* The **host** runs the same `map_load_to_torque_limit()` logic `lerobot` already uses
  (speed-gate so feedback only applies when a joint is actually stalled/blocked, then
  threshold + scale from the load reading) and sends the **already-computed** result to the
  **leader** as `TorqueLimitCommandPacket` — per-joint `torque_enable` + `torque_limit`.
* The **leader**'s firmware does no computation at all: it just writes `Torque_Enable` then
  `Torque_Limit` (Feetech addr 48) / the Dynamixel equivalent to its own motors in that order,
  mirroring `so_leader.py`'s `send_feedback()` write sequence exactly. The leader's motors stay
  in **position control mode** throughout — this caps effort, it doesn't switch them to
  current/PWM control — so the arm "stiffens" rather than going limp or fighting the operator.
* This only works when a host PC is in the loop (§3.2's PC-to-Arm path), not the pure
  standalone Arm-to-Arm ESP-NOW path (there's no host there to do the computation). The PC
  reaches the nodes either over WiFi/HTTP to whichever unit's SoftAP it joins (§3.2's
  symmetric-AP design, relaying to the peer over ESP-NOW as needed, `bridge.py`) or over the
  Hub's USB-serial link (§3.4, `bridge_hub.py`) — the latter being the current Run Mode path,
  since Run Mode runs no SoftAP at all.

### 4.2 Time Synchronization

Actions and observations need to line up across three independent clocks (PC, Leader,
Follower). Two options were considered and one was rejected:

* **PTP (IEEE 1588) — rejected.** PTP's well-known sub-microsecond precision comes from
  *hardware* timestamping at the PHY/MAC layer. The ESP32-C3 has no Ethernet peripheral at
  all, and its WiFi radio doesn't support IEEE-1588 hardware timestamp tagging either — so a
  software-only PTP stack on this chip gets no benefit over software-timestamped NTP, while
  costing real implementation complexity (no first-party ESP-IDF support; a third-party stack
  would need porting).
* **Plain NTP/SNTP — usable, but not sufficient for tight alignment on its own.** ESP-IDF's
  built-in SNTP client (`esp_sntp`) is trivial to wire up and fine for giving every device a
  human-readable wall-clock timestamp (useful for logs and dataset recording), but it's a
  generic protocol talking to a generic server — it doesn't know this is a closed 3-node
  network with the PC already acting as the system's brain.
* **Chosen approach: a lightweight custom clock-offset exchange riding on `HeartbeatPacket`**
  (§4), using the same 4-timestamp round-trip math NTP itself uses internally (often called
  Cristian's algorithm): `offset = ((T2 - T1) + (T3 - T4)) / 2`, where T1/T4 are the pinging
  device's own send/receive times and T2/T3 are the peer's receive/reply-send times echoed
  back in the reply. Re-run on a regular heartbeat cadence so offsets stay current as clock
  drift accumulates. The PC acts as time authority; each arm maintains a learned offset
  relative to the PC's clock and converts its own `PacketHeader.timestamp_us` readings through
  that offset when reporting or logging. This reuses infrastructure the spec already has
  (`MSG_HEARTBEAT`, the header's `timestamp_us`) instead of adding a second protocol stack,
  and reaches the same practical precision ceiling a software PTP implementation would on this
  same hardware anyway.
* **Expected precision: single-digit milliseconds** — realistically ~1–5ms on a quiet,
  dedicated SoftAP link, likely worse (5–15ms+) under WiFi contention or retries. This is
  *not* microsecond-level, and no synchronization scheme on this hardware (PTP included) would
  get you there without hardware timestamping support this chip doesn't have. For context:
  this is still comfortably finer than human reaction time and well under typical teleoperation
  control-loop periods, so it should be sufficient for action/observation alignment purposes
  — but it's worth setting that expectation now rather than discovering it later.
* `PacketHeader.timestamp_us` and `PairedPosePacket.sequence_id` serve different purposes and
  both stay: the timestamp is for *temporal* alignment across devices (via the learned
  offset above), the sequence number is for cheap, clock-independent drop/reorder/duplicate
  detection — the same split RTP uses for exactly this reason.

## 5. Dynamic Pairing State Machine

```
               [ UNPAIRED / BEACONING ]
                          |
              +-----------+-----------+
              |                       |
     (Web UI "Pair" Click)     (Hardware Button 3s)
              |                       |
              v                       v
     [ TARGET SELECTED ]      [ WPS PROXIMITY SCAN ]
              |                       |
              +-----------+-----------+
                          |
                          v
               [ SEND MSG_PAIR_BIND ]
                          |
              (Receive MSG_PAIR_CONFIRM)
                          |
                          v
         [ WRITE PEER MAC TO FLASH (NVS) ]
                          |
                          v
         [ APPLY NEUTRAL POSE & ENGAGE ]
                          |
                          v
          [ ACTIVE TELEOPERATION STREAM ]
```

### Safety Interlocks
1. **Torque Safe State:** Any transition into pairing or disconnect disables motor torque (`torqueOff()`) until a valid, synchronized pose vector is confirmed.
2. **Channel Lock:** All devices lock to Wi-Fi Channel 1 to ensure seamless concurrent SoftAP and ESP-NOW routing.
3. **Proximity Thresholding:** In button-pairing mode, if multiple beacons are detected, the system binds exclusively to the device with the highest RSSI ($> -50\text{ dBm}$, within $\sim1\text{ meter}$).

### Leader/Follower Role: One Firmware, Runtime-Assigned

Every Cereb unit runs the **same firmware binary** — there is no `ROLE_LEADER` /
`ROLE_FOLLOWER` compile-time split, no per-role build variant to flash. Role is a value in
`device_meta.json` (NVS), resolved at pairing time, not at flash time:

* **Assignment comes from the pairing handshake direction, not a separate control.** Whoever
  *initiates* `MSG_PAIR_BIND` becomes `ROLE_LEADER`; whoever responds with
  `MSG_PAIR_CONFIRM` becomes `ROLE_FOLLOWER`. The existing Web UI "Pair" click and hardware
  button flows above already produce a role as a natural side effect of who-pairs-with-whom —
  no new UI surface is required, though the Web UI may still expose an explicit "swap roles"
  override for flexibility.
* **Code stays role-agnostic everywhere except one place.** The actual leader/follower
  difference is narrow: a leader reads its own motors and proactively sends
  `PairedPosePacket`; a follower proactively sends `PairedFeedbackPacket` and reacts to
  received pose packets by writing its motors. Everything else — notably
  `TorqueLimitCommandPacket` handling (§4.1) — is symmetric: *any* unit that receives
  `MSG_TORQUE_LIMIT_SET` just applies it, with no role check at all. `paired_mesh.cpp` should
  have exactly one `if (role == ROLE_LEADER)`-shaped decision (what to proactively originate
  each tick); everything else is a `switch (msg_type)` dispatch in the receive callback,
  identical code regardless of role. If role checks start spreading beyond that one spot,
  that's a signal something's modeled wrong.
* **Why not two firmware variants instead** (`#ifdef ROLE_LEADER`, built from the same source
  tree): simpler to reason about per-unit, but re-roling a device means reflashing it, which
  contradicts both "maintain the same set of code" and §1's own "bind arbitrary leader and
  follower arms" promise. Only reach for this if the runtime state machine above turns out to
  add real complexity in practice — it shouldn't, given how thin the actual role-dependent
  surface is.
* **The "swap roles override" above is implemented**, as a *pinned* role (§6.4) rather than a
  one-off swap action: pin Leader, pin Follower, or leave it Auto. A pinned role takes priority
  over the MAC-comparison stand-in outright (see §6.4 for the exact precedence rules and the
  conflict case), and persists in NVS across reboots.
* **Pairing reliability, bench-identified and fixed:** `MSG_PAIR_BIND` is resent on the same
  500ms cadence as beaconing (not sent once-only), since ESP-NOW has no built-in
  application-level ack/retry for this handshake and an isolated single send can be lost.
  Separately, a paired unit now detects its peer disappearing (reboot, power loss, out of
  range) via a **receive-side liveness timeout**: both sides already ping each other every
  1000ms regardless of role (`sendHeartbeatPing`, unconditional while paired), so
  `checkPeerTimeout()` falls back to `UNPAIRED` — deleting the stale ESP-NOW peer entry and
  clearing pairing state — if no packet at all (heartbeat, pose, or otherwise) has arrived from
  the peer's MAC in 3500ms (3.5x the ping interval, enough margin to absorb a couple of
  isolated lost packets without false-tripping). Once unpaired, normal beaconing/negotiation
  (honoring whatever role is pinned via §6.4, if any) takes over automatically — no manual
  reset required. Bench-validated: rebooting one of two paired units while the other stayed up
  reliably reproduced the stuck state before this fix, and reliably self-healed within ~4
  seconds after it.

---

## 6. Device Profile System (Extensibility Layer)

This is the mechanism that makes "support more models in the future" concrete rather than
aspirational. Two different kinds of extensibility are handled deliberately differently:

* **A new device on an *already-supported* motor protocol** (e.g. a future 7-DOF Feetech arm,
  or a different Dynamixel-based hand) needs **zero firmware changes** — just a new profile
  file (§6.2).
* **A genuinely new motor protocol family** (e.g. a future CAN-bus or Modbus actuator) needs a
  new C++ class implementing the shared `MotorProtocol` interface (§6.3) — firmware work, but
  scoped to one file, with nothing else in the codebase touching protocol-specific framing.

### 6.1 Device Type Registry

`device_type` in the wire protocol (§4) is an open-ended registry, defined once in `config.h`:

```cpp
enum DeviceType : uint8_t {
  DEVICE_SO101_ARM   = 0x01,  // Feetech STS3215, 6 DOF
  DEVICE_LEAP_HAND   = 0x02,  // Dynamixel XC330, 16 DOF
  // 0x03+ reserved for future devices -- add here, nowhere else, when a new
  // device is brought up (plus its corresponding profile JSON, §6.2).
};

enum MotorProtocolType : uint8_t {
  PROTOCOL_DYNAMIXEL_P2 = 0x01,
  PROTOCOL_FEETECH_STS  = 0x02,
  // New motor protocol families are appended here as they're implemented.
};
```

### 6.2 Device Profile (data-driven, not compiled in)

Stored as JSON in LittleFS (`/profiles/<device_name>.json`), loaded at boot according to
`device_meta.json`'s active profile reference, and cached into the `calibration.json` NVS
structure described in §3.3:

```json
{
  "device_type": 1,
  "device_name": "SO-101",
  "motor_protocol": "FEETECH_STS",
  "baud_rate": 1000000,
  "motor_rail_voltage_mv": 7400,
  "joint_count": 6,
  "motor_ids": [1, 2, 3, 4, 5, 6],
  "zero_offsets": [0, 0, 0, 0, 0, 0],
  "min_limits": [-2048, -2048, -2048, -2048, -2048, -2048],
  "max_limits": [2048, 2048, 2048, 2048, 2048, 2048],
  "polarity_flags": [0, 0, 0, 0, 0, 0]
}
```

Bringing up a new device that uses an already-supported `motor_protocol` is: write one of
these JSON files, flash nothing. `motor_rail_voltage_mv` drives the configurable buck stage
decided in §2.2.

### 6.3 `MotorProtocol` Interface

`motor_bus.h` defines one abstract interface; `motor_bus.cpp` and sibling files provide one
concrete implementation per supported protocol family. Nothing in `paired_mesh.cpp`,
`web_gateway.cpp`, or the pairing state machine (§5) is aware of which concrete protocol is
active — they only ever call through this interface.

```cpp
class MotorProtocol {
 public:
  virtual bool begin(uint32_t baud_rate) = 0;
  virtual bool ping(uint8_t motor_id) = 0;
  virtual bool readPosition(uint8_t motor_id, int16_t &out_position) = 0;
  virtual bool writePosition(uint8_t motor_id, int16_t position) = 0;
  virtual bool setTorqueEnabled(uint8_t motor_id, bool enable) = 0;
  // Present_Load/Present_Velocity-style telemetry and torque-limit application (section
  // 4.1) -- 0-1000 range, Feetech/Dynamixel convention.
  virtual bool readLoad(uint8_t motor_id, uint16_t &out_load, uint16_t &out_speed) = 0;
  virtual bool setTorqueLimit(uint8_t motor_id, uint16_t limit) = 0;
  virtual ~MotorProtocol() = default;
};

class DynamixelP2Protocol : public MotorProtocol { /* ... */ };
class FeetechSTSProtocol  : public MotorProtocol { /* ... */ };

// Phase 1 stand-in (§7) -- no hardware required. Generates plausible fake position data
// (e.g. a slow sine sweep per joint) so paired_mesh.cpp and web_gateway.cpp have something
// real to stream and display before the AHC126 buffer ICs and real motors are available.
class MockMotorProtocol : public MotorProtocol { /* ... */ };

// Selected at boot from the active device profile's motor_protocol field.
MotorProtocol *createMotorProtocol(MotorProtocolType type);
```

### 6.4 Unit Identity: MAC, Arm Type, and Pinned Role (persisted, web-configurable)

Every unit needs a stable identity independent of whatever device profile or role it's
currently running, both so the symmetric-AP topology (§3.2) is navigable (which physical unit
is which, once the PC could be attached to either) and so a user can explicitly pin a role or
arm type rather than always relying on auto-negotiation (§5).

* **MAC address as Arm ID.** Each unit's own MAC (`WiFi.macAddress()`) is shown on its
  dashboard and included in `/api/status`'s `mac` field — it's already unique, stable across
  reboots, and printed on nothing else, so it doubles as a human-readable arm identifier
  without needing a separate serial-number scheme.
* **Pinned role, stored in NVS.** A unit's role defaults to **Auto** (today's MAC-comparison
  pairing stand-in, §5), but can be pinned to Leader or Follower from the dashboard. A pinned
  role is announced in the pairing beacon's `role` field and takes priority over MAC comparison
  outright: a pinned Leader always initiates `MSG_PAIR_BIND`, a pinned Follower always waits,
  and an Auto unit paired against a pinned peer adopts the complementary role for that session
  (without persisting it — only an explicit pin persists). Two units pinned to the *same* role
  detect the conflict at discovery time and simply don't pair, rather than racing.
* **Arm type, stored in NVS.** Selects which device profile to load (§6.2) by name
  (`DEVICE_SO101_ARM` → `/profiles/so101.json`, etc.) and which `MotorProtocol` family backs
  it. If no profile JSON exists yet for the selected type (expected for SO-101/Leap Hand until
  their calibration profiles are written, §7 Phase 2), the firmware falls back to safe
  in-memory defaults for that type (correct `device_type`/`motor_protocol`/`joint_count`, no
  real calibration data) rather than silently reverting to Mock — so the arm-type selection
  stays meaningful and persisted even before a real profile is written.
* **Motor-bus baud rate, stored in NVS.** A separate dashboard dropdown (`CerebSettings::
  baud_rate`), not inferred from arm type, since two units of the same type can legitimately run
  at different rates. Changing the arm type pre-fills the documented default (1,000,000 for
  SO-101, 4,000,000 for LEAP Hand), but the dropdown can still be overridden before saving. The
  saved value always wins over the arm type's default or a profile JSON's `baud_rate`.
* **Reload on power-up.** These settings are read once at boot, before device-profile loading
  and `PairedMesh::begin()`. Changing either from the dashboard (`POST /api/settings`) saves to
  NVS and reboots the unit immediately rather than attempting to re-initialize the profile,
  motor protocol, and mesh state live — simpler, and consistent with how a role change ought to
  behave anyway (a different role changes which messages a unit sends/accepts, not something to
  hot-swap mid-session).

### 6.5 V2 Architecture: One Firmware Image, Device Role + Operating Mode Selection

**Status: implemented and bench-validated** on the full three-board setup (two nodes + Hub).
Supersedes the Hub-is-a-separate-PlatformIO-project design from §3.4: `hub_firmware/` has been
merged into `firmware/`, one firmware image now serves either device role, selected via
Configuration AP Mode exactly the way arm type and pairing role already were — not by which of
two separate builds got flashed onto a given board.

**Motivation.** Two separate firmware trees meant real duplication (the Hub reimplemented its
own copy of `config.h`'s packet layout via an include-path hack rather than a shared library)
and made it impossible for a single physical unit to be reconfigured between roles without a
full reflash. A unit's role is exactly the same *kind* of choice as arm type or pairing role —
something set once via the dashboard, not baked into which binary happened to get flashed.

**`CerebSettings` additions** (`settings_store.h`): `DeviceRole device_role` (`NODE`/`HUB`,
first thing the dashboard asks), `NodeWorkingMode node_mode` (Node-only), `HubMode hub_mode`
(Hub-only). Configuration Mode's dashboard and live preview are otherwise unchanged — it still
always previews as a generic Node (Mock motor, arm-type/role fields) regardless of what gets
saved, exactly as before; `device_role` only takes effect once Run Mode actually commits to it.

**Node operating modes** (`node_mode.h/.cpp`):
* **`paired`** — today's original Run Mode behavior: direct Leader/Follower pairing via
  `PairedMesh`, independent of any Hub. It now drives real SO-101 arms; see "Paired mode with
  real SO-101 arms" below. **No regression** from pre-V2 behavior, confirmed on
  hardware (clean pairing, valid heartbeat round-trip timing, identical to before the merge).
  One real behavior change from pre-V2, intentional: a `paired`-mode node no longer registers
  with a Hub at all (previously, Run Mode always ran `HubClient` opportunistically alongside
  pairing). A Hub observing a `paired` pair now does so passively, via its own `monitor` mode
  below — participating in the registration handshake was never load-bearing for a
  direct Leader/Follower link and only added unneeded channel traffic.
* **`wireless`** — new. The wireless equivalent of `wired` below: an opaque, protocol-agnostic
  byte relay from the PC, through the Hub, onto this node's own motor bus — "any valid command
  from the PC to the arm via the Hub↔Node path," not a specific command type. No Leader/Follower
  pairing (`PairedMesh::setPairingEnabled(false)`, new — keeps the ESP-NOW transport/receive
  callback alive for `HubClient` without running the pairing state machine at all, since there's
  no peer in this mode). **Confirmed end-to-end on hardware**: registers with a `bridge`-mode
  Hub, and a real `MSG_HUB_RAW_RELAY` request sent PC→Hub→Node→(motor bus)→Node→Hub→PC round-
  tripped correctly (reported back as "no reply" since no real motor was attached to echo
  anything — exactly the expected outcome, not a failure).
* **`wired`** — new. Mode 1 (§3.1) finally implemented: a continuous, direction-inferred byte
  relay between USB serial and the motor UART, no ESP-NOW/WiFi involved at all. Direction is
  inferred from which side currently has bytes pending. The bus turns back to RX as soon as
  the host's burst is drained and flushed. An earlier 2ms quiet-gap wait was far longer than a
  servo's ~10–15µs reply latency and missed every reply (§7 Phase 2). **Validated on hardware**
  against a real SO-101 and LEAP Hand through their real SDKs and the Feetech debug GUI (§3.1,
  §7 Phase 2).

**Hub operating modes** (`hub_mode.h/.cpp`):
* **`bridge`** — today's original (and, pre-V2, only) Hub behavior, moved here verbatim from
  `firmware/src/mesh/hub_mode.cpp`, extended with `MSG_HUB_RAW_RELAY` forwarding for `wireless`-mode
  nodes (reuses the existing `NodeRegistry` node_index↔MAC lookup and PC↔Hub serial framing —
  the Hub doesn't parse or validate relay payloads itself, same "dumb pipe" treatment
  `MSG_TORQUE_LIMIT_SET` already gets). **Confirmed zero regression** on hardware.
* **`monitor`** — new. Passive: never transmits anything over ESP-NOW. Uses WiFi promiscuous
  mode to observe node-to-node traffic directly, since that traffic is unicast between the two
  nodes and therefore invisible to a normal ESP-NOW receive callback on a third device (ESP-NOW
  only delivers packets addressed to you, or broadcast). Manually parses the raw 802.11 vendor
  action frame (Category 0x7F + Espressif's OUI) and the vendor-specific information element
  inside it (tag 0xDD, OUI again, type/version) to recover the actual ESP-NOW payload, then
  reports it to the PC verbatim over the existing serial framing, keyed by the packet's own
  `msg_type` so host tooling reuses whatever decoder already exists for that packet type.
  **This was flagged going in as the single highest-uncertainty part of the whole V2 design** —
  the exact byte layout was reconstructed from general knowledge of how ESP-NOW rides 802.11
  action frames, not from a verified packet capture, and bounds-checked throughout so a wrong
  offset would fail safe (nothing detected) rather than crash or misbehave. **Confirmed correct
  on the first real-hardware test**, against genuine live traffic from an active `paired` pair:
  decoded 460 `MSG_PAIRED_POSE`, 50 `MSG_PAIRED_FEEDBACK`, and 33 `MSG_HEARTBEAT` frames over a
  5-second window, at rates matching each packet type's known send interval (pose at ~50Hz from
  the Leader, feedback at exactly 10Hz from the Follower) — not just "something decoded," but
  decoded at the *correct, independently-known* rate, which is strong evidence the parsing is
  genuinely correct rather than coincidentally producing plausible-looking garbage.

**`MSG_HUB_RAW_RELAY` / `HubRawRelayPacket`** (`config.h`): the wire format both `wireless`
mode and `bridge` mode's new forwarding path share. Usable payload is ESP-NOW's 250-byte frame
ceiling minus the struct's own header/status/length overhead (243 bytes) — deliberately **not**
fragmented across multiple ESP-NOW messages for anything larger (a real, scoped-out piece of
complexity: sequencing, reassembly, and partial-loss handling for a case with no observed real
need yet, since there was no real host SDK traffic to test against without hardware). An explicit
`ok` status byte (`RawRelayStatus`: `RELAY_OK` / `RELAY_ERR_TOO_LARGE` / `RELAY_ERR_UNREACHABLE`
/ `RELAY_ERR_BUS_TIMEOUT`) means an oversized request gets rejected immediately and visibly
rather than silently dropped or left to time out ambiguously.

**Canonical mode pairings.** Node operating mode and Hub operating mode aren't independent
choices — each Node mode has exactly one Hub counterpart that makes sense with it (or none at
all), and the dashboard's own option text (`web_gateway.cpp`) hints at this directly rather than
leaving it to be discovered:

| Node mode     | Hub counterpart        | Why                                                                                   |
|---------------|-------------------------|----------------------------------------------------------------------------------------|
| `wireless`    | `bridge`                | `wireless` *is* a Hub-tunneled relay — it has no function at all without a Hub registering it. |
| `paired`      | `monitor`, or no Hub    | The Leader/Follower link is direct and self-sufficient; a Hub only ever observes passively here, never participates (a `bridge`-mode Hub would just see `active=0`, same as the original V2 bench runs above). |
| `wired`       | *(none)*                | Entirely local (USB↔motor-bus), no ESP-NOW at all — a Hub is irrelevant to this mode. |

Nothing in firmware *enforces* this table — e.g. a `paired` node and a `bridge`-mode Hub booted
together is harmless (confirmed earlier in this section: the Hub just shows `active=0`), and
mismatches like a lone `wireless` node with no Hub powered on fail safe (the node sits in
`hub=searching` forever, not a crash). The table is operator guidance, not a safety interlock.

### 6.6 Firmware Identity and Over-the-Air Updates

**Identity** (`firmware/include/build_info.h`). Each image records:

| Field | Source | Example |
|---|---|---|
| Firmware version | `CEREB_FIRMWARE_VERSION`, from `firmware/VERSION` (CHANGELOG.md) | `0.4.0` |
| Hardware version | `CEREB_HARDWARE_VERSION`, default from the board header: the Cereb carrier board's revision for the C3 modules, the HAT's own revision | `v1`, `v2`, `A` |
| Board | platformio env -> `include/boards/*.h` | `cereb-carrier-v2-c3` "Cereb carrier v2 (XIAO ESP32-C3)" (`cereb-carrier-v2` before 2026-11-29), `cereb-carrier-v2-c5`, `ws-bus-servo-hat-a` "Waveshare Bus Servo Driver HAT (A)" |
| Protocol version | `CEREB_PROTOCOL_VERSION`, config.h | `3` |

They are printed at boot, served by `GET /api/info` (with build time, chip model/revision,
flash size, running slot and trial state) and shown in the dashboard's Version box. The image
also embeds them as a plain-text marker, `CEREB-IMAGE;board=..;hw=..;fw=..;proto=..;`, so an
uploader can tell what a `.bin` is without running it.

**Update path.** Configuration AP Mode only -- Run Mode has no web server (§3.4), and an
update is a deliberate bench action. `POST /api/ota?board=..&hw=..` takes a multipart upload
and streams it into the spare app slot (the default 4MB layout already has two 1.25MB slots,
app0/app1; the image is ~0.9MB). The board refuses an upload whose `board`/`hw` (read by the
uploader from the marker) differ from its own; `Update.end()` then verifies the image header,
chip type and checksum before switching the boot slot. Settings in NVS are untouched.
`cereb-ota` and the dashboard both check the marker against `/api/info` first.

**Trial and rollback** (`firmware/src/ota.cpp`). The bootloader has app rollback enabled.
`verifyRollbackLater()` (Arduino-ESP32 hook, C linkage) returns true, so a new image boots in
`PENDING_VERIFY`; `otaLoop()` confirms it after 15s of running. A reset before then (crash,
or power cycle after a hang) boots the previous slot. USB-flashed images are never on trial.

**Hub bench test** (XIAO Hub, 2026-10-14):
- Upload over the SoftAP: 937,792 bytes in 8.8-10.7s.
- New image booted from the other slot, on trial, confirmed after 15s; the Hub resumed
  monitor mode with 0 missed paired-mode packets.
- An image built with `CEREB_OTA_CRASH_TEST` (aborts in setup()) crashed once and the
  bootloader returned to the previous image.
- Refused: a SuperMini image (by the script, and by the board with a forged `board=`), an
  upload naming no board, and a file without the marker.

Not done: updating Nodes over ESP-NOW through the Hub (fleet updates without the SoftAP), and
image signing -- any client on a board's open SoftAP can upload while it is in
Configuration AP Mode.

## 8. Code layout

One image for both roles (§6.5). Two rules hold everywhere:

- **Keep `loop()` non-blocking, and never do serial I/O in the ESP-NOW receive callback.** The
  callback runs in the WiFi task (in parallel with `loop()` on the HAT's dual-core ESP32,
  preempting it on the single-core C3 and C5): it copies each packet into a FreeRTOS queue and
  `loop()` handles it.
- **Subtract timestamps written by another task safely:** read the stored value first and the
  clock second, inside the same critical section (§4.2.3).

Where things live:

1. `include/config.h`: board selection (`CEREB_BOARD_*`, pins in `include/boards/`), constants,
   every ESP-NOW packet struct and `MessageType`, and the `DeviceType`/`MotorProtocolType`
   registries (§6.1).
2. `src/motor/`: `motor_bus.*` (abstract `MotorProtocol`, §6.3, and its factory),
   `half_duplex_bus.*` (DIR/RX_ENABLE-gated UART transactions), `feetech_packet.*` /
   `dynamixel_packet.*` (dependency-free packet logic, tested natively), one
   `motor_protocol_<family>.*` per protocol family plus the mock, `device_profile.*` (LittleFS
   profile JSON, §6.2), the CAN driver (`can_bus.*`) and the Configuration Mode tools (bus scan,
   servo test, RS-485 and CAN checks, PiPER watch).
3. `src/mesh/`: `paired_mesh.*` (Leader/Follower pairing, pose streaming, heartbeat clock sync,
   §4.2/§5), `hub_client.*` (a node's Hub registration, §3.4), `node_mode.*`
   (`paired`/`wireless`/`wired`), `hub_mode.*` (`bridge`/`monitor`), `node_registry.*` (the
   Hub's node_index-to-MAC table) and `wireless_can.*`.
4. `src/transport/`: PC-to-Hub USB-serial framing (`serial_framing.*`, §3.4.1) and slcan for
   wired CAN.
5. `src/net/usb_wifi.*`: the Hub's `dongle` and `hotspot` modes (the PC's WiFi over USB).
6. `src/paired/`: the SO-101 leader/follower arm and lerobot normalization.
7. `src/system/`: `settings_store.*` (NVS-backed `CerebSettings`, including the `configured`
   flag that selects Configuration Mode or Run Mode), `web_gateway.*` (Configuration Mode's
   SoftAP dashboard and `/api/*`), `ota.*` (§6.6) and `diagnostics.*`.
8. `src/main.cpp`: boot-path selection (Configuration or Run Mode, the BOOT button and USB
   `config` escape), then dispatch to the configured node or Hub mode.
