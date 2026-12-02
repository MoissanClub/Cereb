# Bring-up notes

How the design got to where it is: implementation status write-ups, the bugs found on hardware and
their root causes, and the validation runs. Moved out of the spec verbatim, in spec order; each
part is headed by the spec section it came from. The current design is in
[architecture.md](../architecture.md).

File paths and script names are as they were when each part was written; the current layout
is in [CONTRIBUTING.md](../../CONTRIBUTING.md#where-things-live) (`host/*.py` moved into `host/cereb/`,
`host/tests/` and `host/experiments/`; the C++ tests into `firmware/test/native/`).

## §3.4.1 Hub Bridge: Implementation Status (bench-validated on hardware)

Originally built as a separate PlatformIO project (`hub_firmware/`) sharing `config.h` via an
include path; since merged into the single `firmware/` image (§6.5). The Hub's behavior now
lives in `firmware/src/mesh/hub_mode.cpp` and `node_registry.*`, its PC framing in
`firmware/src/transport/serial_framing.*`. File paths below reflect the current layout.

**Terminology note:** the ESP32-C3 unit running the arm/hand firmware (Leader or Follower) is
called a **node** throughout this section and in code, not "arm" — a Hub might just as easily
be bridging a Leap Hand node as an SO-101 arm node, and "arm_index" was a misnomer given the
project's own stated extensibility (§6.1). Renamed everywhere in the Hub code and
`host/hub_serial.py`, including the registry file (`arm_registry.h` → `node_registry.h`).

* **New wire-protocol pieces** (`config.h`, shared by both firmwares): `MSG_HUB_ANNOUNCE`,
  `MSG_HUB_REGISTER`, `MSG_HUB_REGISTER_ACK`, `MSG_HUB_STATUS`, `MSG_HUB_HEARTBEAT` (§4.2.3);
  `HubRegisterPacket`, `HubRegisterAckPacket`, `HubStatusPacket` (114 bytes — the hub-path
  equivalent of `GET /api/status`'s position/load/speed fields plus the new §4.2.3 sync
  fields, since a Run Mode node has no WebServer to serve that over HTTP anymore).
  `MSG_TORQUE_LIMIT_SET`/`TorqueLimitCommandPacket` are reused verbatim from §4.1 — same
  struct, same handling, the Hub is just a new way for it to arrive.
* **Hub↔PC serial framing** (`firmware/src/transport/serial_framing.h`): magic bytes `0xC3 0xEB`
  + `msg_type` + `node_index` + `uint16` length + payload + a 16-bit wrapping-sum checksum, plus
  (§4.2.3) a pair of framing-layer-only ping/pong msg_types outside `config.h`'s enum entirely
  since they never touch ESP-NOW. The framing-layer-only msg_types are `kFrameMsgPcPing`/
  `kFrameMsgPcPong` (`0xE0`/`0xE1`) and `kFrameMsgPcNodeListQuery`/`kFrameMsgPcNodeListReply`
  (`0xE2`/`0xE3`) — the latter lets the PC ask the Hub for its current registry (each node's
  index, MAC, device_type, joint_count) on demand, instead of having to catch a live
  `MSG_HUB_REGISTER_ACK` at the moment a node registered (`host/list_nodes.py`,
  `hub_serial.query_node_list()`). Checksum deliberately not CRC16 — this is a same-box USB
  link, not a wireless one, so its real job is rejecting false-positive magic-byte matches
  inside ordinary `Serial.print()` debug text sharing the same wire, not correcting bit errors.
  Confirmed working in practice: the Hub's own debug logging and framed binary traffic coexist
  on the same serial connection throughout testing with no observed corruption.
* **Concurrency correctness, specifically designed around, not discovered the hard way this
  time:** the ESP-NOW receive callback runs in a different FreeRTOS task context than `loop()`.
  The Hub never calls `Serial.write()` from inside that callback — it only pushes a small
  struct onto a `QueueHandle_t` (via `xQueueSend`, itself task-safe), and all actual frame
  writes happen from `loop()` draining that queue. The node MAC↔index table
  (`firmware/src/mesh/node_registry.h`) is touched from both contexts (written during
  registration, read during outbound command routing), so every access goes through a
  `portMUX_TYPE` critical section.
* **Node side** (`firmware/src/mesh/hub_client.h/.cpp`, new): registers on hearing
  `MSG_HUB_ANNOUNCE` (resending every 500ms until acknowledged, same resend-until-acked pattern
  as `MSG_PAIR_BIND`'s fix from an earlier round), then pushes `HubStatusPacket` at 10Hz once
  registered. `TeleopMesh` gained a single dispatch hook (`setHubClient()` /
  `handleTorqueLimitCommand()`, the latter now also shared by `web_gateway.cpp`'s HTTP path) so
  `HubClient` gets first look at every received packet without a second ESP-NOW callback
  registration (ESP-NOW only allows one, process-wide).
* **Run Mode / Configuration Mode split** (`settings_store.h`'s new `configured` flag,
  `main.cpp`): first boot (or NVS cleared) → Configuration AP Mode exactly as before. Once
  settings are saved once → next boot enters Run Mode (no `WiFi.softAP()`, no `WebGateway` at
  all) and begins Hub registration instead. The re-entry mechanism from point 4 of the node
  lifecycle list above: a 2-second window at boot, reusing the existing USB serial connection
  — type `config` + Enter within the window to stay in Configuration Mode for that boot without
  touching NVS. Bench-confirmed working (and confirmed that *not* typing it correctly proceeds
  into Run Mode).
* **BOOT-button re-entry to Configuration Mode** (`main.cpp`, resolves point 4 of the node
  lifecycle list above): the ESP32-C3's "BOOT" button, wired to GPIO9 on every common dev board
  including "SuperMini"-style ones (`config.h`'s `PIN_BOOT_BUTTON`), gives a no-serial-needed
  way to force Configuration Mode. GPIO9 doubles as a boot-mode strapping pin — the ROM
  bootloader samples it for a few ms immediately after *any* reset (EN button, power-on, or a
  software `ESP.restart()` all go through the same ROM boot-mode decision) and drops into UART
  download mode instead of booting firmware if it's LOW at that instant — so this is only ever
  read as a plain button well after a reset has already completed, never held across one:
  - At boot, holding BOOT satisfies the existing 2-second escape-hatch window the same as typing
    `config` + Enter (`checkReconfigureEscapeHatch()`), since that window only runs once the app
    is already executing.
  - From Run Mode, holding BOOT for 3 seconds (`checkButtonLongPress()`, polled once per `loop()`
    iteration) logs an acknowledgement, **waits for release** (never calls `ESP.restart()` while
    GPIO9 is still LOW — that would re-trigger the same strapping-pin hazard, self-inflicted this
    time), then reboots. An `RTC_NOINIT_ATTR` marker (`g_force_config_marker`, validated against
    a magic constant since this memory holds indeterminate garbage after a true power-on/
    brownout reset, only reliably surviving a software `ESP.restart()`) carries "force
    Configuration Mode" across that one specific reboot, so the user doesn't need to repeat the
    button gesture a second time right after the reboot completes.
* **LED mode/pairing indicator** (`main.cpp`): since only one of the board's two LEDs is
  firmware-controllable (the other is a fixed power-indicator hardwired to 3.3V, no GPIO), it's
  overloaded to show both pieces of state on a single LED: solid on = Configuration AP Mode,
  slow blink (2Hz) = Run Mode, unpaired/beaconing, fast blink (10Hz) = Run Mode, paired.
  **Bug found and fixed during bring-up, three compounding causes, all confirmed on hardware
  across all three ESP32-C3 units.**

  1. The `esp32-c3-devkitm-1` board variant Arduino-ESP32 builds against
     (`variants/esp32c3/pins_arduino.h`) defines `LED_BUILTIN`/`RGB_BUILTIN` as a sentinel value
     (`SOC_GPIO_PIN_COUNT+8`), not a real GPIO number — it *assumes* every board wires GPIO8 to
     a WS2812 addressable RGB LED and drives it via RMT (`esp32-hal-rgb-led.c`) whenever
     `digitalWrite()` sees that sentinel pin number, rather than a plain GPIO write. Our actual
     boards ("ESP32-C3 SuperMini" clones) do **not** match that assumption — confirmed by
     driving literal pin `8` directly (bypassing `LED_BUILTIN` entirely) and seeing a real,
     correctly-timed blink, which a board with a true WS2812 there would not produce from plain
     digitalWrite toggling. The variant header's assumption is simply wrong for this hardware,
     and no `#ifndef LED_BUILTIN` guard can detect or fix a mismatch like that.
  2. Compounding it: the original blink code toggled via
     `digitalWrite(LED_BUILTIN, !digitalRead(LED_BUILTIN))` — `digitalRead()` has no matching
     special case for the `RGB_BUILTIN` sentinel, so it called `gpio_get_level()` on that
     out-of-range pin number and always returned a fixed value, meaning the toggle never
     actually flipped (every call read back the same value and wrote the same color), even
     before accounting for the WS2812-vs-plain-LED mismatch above.
  3. Even after fixing both of the above (via `config.h`'s `PIN_STATUS_LED`, literal GPIO `8`,
     and tracking blink state in a local `static bool` instead of reading it back from the pin),
     Configuration Mode still showed the LED *off* instead of solid-on. Root cause: these
     boards' GPIO8 LED is wired **active-LOW** (`LOW` lights it, `HIGH` turns it off) — the
     reverse of what the original code assumed. Confirmed uniformly across all three bench
     units (not a per-unit wiring difference), so fixed as a single global polarity flip in
     `main.cpp`'s LED-writing code (a `writeLed(bool on)` helper translates a logical lit/unlit
     state into the inverted physical level), not a per-board setting.

  All three symptoms were confirmed independently of the mode/pairing logic itself being
  correct (verified via serial log that an affected board was in fact genuinely paired and in
  Run Mode at the time). Final behavior confirmed on hardware on all three units: solid on in
  Configuration Mode, slow blink in Run Mode while unpaired, fast blink once paired.
* **Bench validation, three ESP32-C3 boards (two nodes + Hub):** both nodes registered with the
  Hub (assigned indices 0 and 1) and streamed decodable `HubStatusPacket` telemetry
  continuously — real position/load/speed values, matching what `/api/status` would have shown
  over HTTP. A `TorqueLimitCommandPacket` sent from a Python script through the Hub to a valid
  node index was accepted silently (no ack, by design — same fire-and-forget convention as the
  existing peer relay); the same command sent to a deliberately-invalid node index was correctly
  rejected with a logged error, confirming the failure path works too, not just the happy path.
  **`Cereb/host/bridge_hub.py`** (new) runs the actual torque-feedback loop over this transport
  end to end, reusing `bridge.py`'s exact computation logic — confirmed computing correct
  torque-limit values from live relayed load data. See §4.2.3 for measured latency on all three
  links and an open reliability issue this same end-to-end run surfaced.
* **Host-side** (`Cereb/host/hub_serial.py`, new): a from-scratch Python mirror of the framing
  and relevant packet layouts (kept in sync manually, documented as such in the file header —
  this is a second independent implementation of the same wire format, not a shared library,
  since one side is Arduino C++ and the other a plain host script).
* **Hub LED connection indicator** (`firmware/src/mesh/hub_mode.cpp`): same board, same `PIN_STATUS_LED`
  (GPIO8, active-LOW) as the node LED above — solid on while waiting for the first node to
  register, fast blink (same 100ms period as a node's own "paired" blink, deliberately matched
  so both ends of the link use the same visual language) once at least one node is registered.
  Surfaced and fixed two liveness gaps while confirming this on hardware, both already-latent
  bugs this just happened to be the first thing to exercise:
  - **Node side** (`firmware/src/mesh/hub_client.h/.cpp`): `HubClient` had no liveness timeout for
    its Hub relationship at all — once `registered_` was set, it unconditionally ignored all
    further `MSG_HUB_ANNOUNCE`/`MSG_HUB_REGISTER_ACK`, with no way to notice the Hub rebooted
    (same MAC, but a fresh, empty `NodeRegistry`) and re-register. Reproduced on hardware:
    reflashing just the Hub while both nodes kept running left them stuck believing they were
    still registered, forever. Fixed by mirroring `TeleopMesh`'s existing peer-liveness-timeout
    pattern exactly — a `checkHubTimeout()`/`unregisterDueToHubLoss()` pair, an 8-second window
    (4x `kHubHeartbeatIntervalMs`) tracked via the Node<->Hub heartbeat replies already being
    exchanged for clock sync (section 4.2.3), same read-stored-value-first ordering and
    cross-task critical section `TeleopMesh::checkPeerTimeout()` already uses, for the same
    race-condition reason.
  - **Hub side** (`firmware/src/mesh/node_registry.h/.cpp`): `NodeRegistry` tracked
    `last_seen_ms` per node but never consulted it anywhere — `count()` (read by both the LED
    indicator and the ANNOUNCE throttling) only ever counted `in_use` flags, which never got
    cleared once set. A node that disappeared without the Hub being told would stay counted
    forever. Fixed with `pruneStale(timeout_ms)`, called every `loop()` iteration.
  - **Split-brain follow-on, also found on hardware**: fixing the two bugs above independently
    exposed a third. `pruneStale()` evicting a node and the node-side fix above are both correct
    in isolation, but `firmware/src/mesh/hub_mode.cpp`'s `MSG_HUB_HEARTBEAT` handler replied
    unconditionally, with no registry check — so a node the Hub had just pruned kept getting
    valid heartbeat replies anyway, which kept satisfying `HubClient`'s own (otherwise correct)
    liveness timeout, so it never noticed the Hub had forgotten it and never re-registered.
    Result: Hub LED solid (truly zero registered nodes), node LED still fast-blinking
    (genuinely believed it was still registered) — indefinitely, on real hardware. Fixed by
    making the heartbeat-reply path registry-aware: reply only to a MAC `NodeRegistry` actually
    has, and `touch()` it on every reply too (a second, independent liveness signal alongside
    `MSG_HUB_STATUS`, which also reduces how often transient contention alone can trigger a
    false prune).
  - **The real cause of a remaining intermittent symptom** (Hub LED briefly going solid for a
    few seconds, node LED staying lit the whole time, self-recovering): initially assumed to be
    the same contention-under-load issue `teleop_mesh.cpp`'s `kPeerTimeoutMs` comment already
    documents (plausible, since board1's continuous 50Hz `TeleopPosePacket` streaming shares the
    same radio channel as Hub traffic), and `kNodeStaleTimeoutMs` was widened from 3s to 6s to
    compensate. Added temporary logging to `pruneStale()` to confirm the real gap sizes before
    settling on a timeout value, and the logged evidence ruled that theory out instead: every
    single prune fired with `gap=4294967295ms` (`UINT32_MAX`), the exact unsigned-subtraction
    wraparound signature, not a plausible few-second contention gap. **Actual root cause:**
    `pruneStale()` read `now = millis()` *before* acquiring `mux_`, the same lock `touch()`
    (called from the ESP-NOW receive callback's task context) uses to write `last_seen_ms` — a
    `touch()` landing in that window could make `last_seen_ms` newer than the already-captured
    `now`, wrapping `now - last_seen_ms` to ~`UINT32_MAX` and pruning instantly regardless of
    real traffic. The exact same bug class `TeleopMesh::checkPeerTimeout()`'s own comment
    already documents and fixes (read the stored value first, `millis()` second) — this is a
    second, independent instance of it, not the same bug recurring. Fixed by moving the `now =
    millis()` read to after `portENTER_CRITICAL(&mux_)`; confirmed zero spurious prunes over a
    90-second hardware observation window afterward. Prompted auditing every other
    `millis()`-subtraction site in both firmware trees for the same ordering mistake — the only
    two cross-task-shared-timestamp sites (`TeleopMesh::checkPeerTimeout()`,
    `HubClient::checkHubTimeout()`) were already ordered correctly; everything else either
    already matched the safe pattern or has no concurrent writer to race against in the first
    place, so no further instances found. `kNodeStaleTimeoutMs` was left at 6s regardless, as a
    reasonable margin against the real (if smaller than first assumed) channel-contention risk.
* **Not yet exercised:** more than two nodes registered at once (bimanual's 4). The raw
  motor-bus pass-through this Hub design was also meant to support is now implemented and
  validated against real servos (§6.5, `wireless` mode).

---

## §4.1.1 Torque feedback: Phase 1 Implementation Status (validated on hardware)

Built and bench-tested end-to-end, including the Host PC side, using synthetic load/speed
data — the same "real pipeline, fake data" approach Phase 1 already uses for pose streaming
(§7):

* `MotorProtocol::readLoad()`/`setTorqueLimit()` (new interface methods, `motor_bus.h`):
  `MockMotorProtocol` derives a plausible time-varying 0–1000 load/speed pattern from the same
  sine motion `readPosition()` already simulates, so there's something real to carry through
  the whole pipeline. The Phase 2 stubs (`DynamixelP2Protocol`/`FeetechSTSProtocol`) fail safe
  (`return false`), same convention as the rest of that interface, citing the real register
  addresses (Feetech `Present_Load`/`Torque_Limit` at 60/48, Dynamixel
  `Present_Current`/`Goal_Current` at 126/102).
* The **Follower** pushes `TeleopFeedbackPacket` to the Leader over ESP-NOW at 10Hz
  (`teleop_mesh.cpp`'s `sendFeedback()`), reusing the link that already exists for the pose
  stream. The **Leader** caches the latest values (`TeleopMesh::hasFeedback()` /
  `feedbackLoad()` / `feedbackSpeed()`) purely for `web_gateway.cpp` to expose — it does no
  computation on them itself, per this section's design.
* `GET /api/status` (every unit) now includes `load`/`speed` arrays and a `has_feedback` flag:
  on a Leader with feedback received, these are the Follower's relayed values; otherwise
  (a Follower, or a Leader before its first feedback packet) they fall back to the unit's own
  local `readLoad()` so the field is never silently absent.
* `POST /api/torque_limit` (every unit, symmetric — no permanent role split in the code) takes
  `{torque_enable: [...], torque_limit: [...]}`. If this unit is Leader, it calls
  `setTorqueEnabled()`/`setTorqueLimit()` on its own motors directly and echoes back what was
  applied. If it isn't, `teleop_mesh.cpp`'s `relayTorqueLimitToPeer()` forwards the same packet
  (reusing `TorqueLimitCommandPacket`/`MSG_TORQUE_LIMIT_SET`, already defined in §4) to its
  paired peer over ESP-NOW, which applies it on arrival — **the relay §3.2 flagged as the one
  cost of the symmetric-AP topology, now implemented.** The receiving side does no role check
  on an incoming `MSG_TORQUE_LIMIT_SET` either: only a Follower ever calls
  `relayTorqueLimitToPeer()`, so arriving there already implies "I'm the intended destination."
* **`Cereb/host/bridge.py`** is the actual Host PC: connects to **either** unit's `/api/status`
  over HTTP (a Follower's own `load`/`speed` is in fact more direct than a Leader's relayed
  copy), computes torque limits via `map_load_to_torque_limit()` — vendored verbatim from
  `lerobot/src/lerobot/teleoperators/torque_feedback.py` into `Cereb/host/torque_feedback.py`
  rather than imported across repos, since that function has zero internal lerobot
  dependencies (stdlib only) and pulling in lerobot's full dependency stack (PyTorch etc.)
  just for one pure-Python module wasn't worth it — then `POST`s the result to
  `/api/torque_limit` on whichever unit it's attached to, applied-or-relayed transparently by
  the firmware. Verified against the real algorithm's math on real hardware (e.g. a relayed
  load of 544, with this script's default 10% threshold and 0.5 per-motor scale, produced
  torque_limit=247, matching `map_load_to_torque_limit()`'s formula exactly), and bench-run for
  20+ continuous seconds (~75+ cycles at 5Hz) attached to the Follower with zero relay
  failures.
* **A real bug surfaced and fixed while building this relay:** the liveness-timeout mechanism
  from the previous round (§5) refreshed on *any* packet from the paired peer's MAC, including
  a `MSG_PAIR_DISCOVERY` beacon — but a peer broadcasting discovery means it considers *itself*
  unpaired (e.g. it just rebooted), the opposite of liveness evidence. Bench-reproduced: once a
  Follower cycled through its own timeout and started re-beaconing, its continued broadcasts
  kept refreshing the Leader's timer forever, leaving the Leader stuck believing it was still
  paired indefinitely. Fixed by excluding `MSG_PAIR_DISCOVERY`/`MSG_PAIR_BIND`/
  `MSG_PAIR_CONFIRM` from the liveness refresh — only actual session traffic (heartbeat, pose,
  feedback, torque-limit) counts now. (An earlier attempt at reacting *immediately* to a
  from-peer discovery packet, rather than waiting out the timeout, was tried and dropped: a
  discovery broadcast sent by the peer moments *before* a handshake completes can still arrive
  after both sides already consider themselves paired, and reacting to that stray packet
  immediately undid the pairing that had just succeeded — a real flapping loop hit on the
  bench. The slower, race-free timeout is the one that shipped.)
* Position/attitude note unchanged from above: the leader's motors stay in position control
  throughout; `torque_limit` just caps effort. `MockMotorProtocol::setTorqueLimit()` has
  nothing physical to apply it to, so it just records the value — that's expected and correct
  for Phase 1, and the only thing left for Phase 2 is swapping in a real
  `MotorProtocol::setTorqueLimit()` behind this same interface.

---

## §6.5 One firmware image: validation and bring-up

**Validated against real SO-101 SDK traffic** (`host/test_so101_raw_relay.py`), closing the
"no real host SDK traffic to test against" gap above: byte-exact SO-101 (STS3215, protocol 0)
sync_write/sync_read packets were generated using lerobot's own `feetech-servo-sdk`
(`scservo_sdk`) — the actual `GroupSyncWrite`/`GroupSyncRead` classes, captured via a PTY
loopback so the real SDK code runs unmodified — then fed through the live wireless raw-relay
path (PC→Hub→Node→Hub→PC) against the already-registered bench Hub+node pair. Results:
`sync_write(Goal_Position, 6 servos)` = 26 bytes, `sync_write(Position+Time+Velocity, 6
servos)` = 50 bytes, `sync_read(Present_Position, 6 servos)` request = 14 bytes — all `RELAY_OK`
with 192–228 bytes of headroom under the 243-byte cap, round-tripping in 2.5–3.1ms (matching
the already-fixed small-payload baseline, §4.2.3). **Conclusion: no fragmentation is needed for
SO-101's actual command traffic** — the unfragmented design holds up against the real protocol,
not just synthetic filler. Single-servo replies through the relay are now verified on real
hardware (see the lerobot bridge below). A real multi-servo `sync_read` reply (up to 72 bytes
across 6 separate per-servo status packets; the math is in the test's own docstring) is now
verified through the `wireless` relay too, along with `HalfDuplexBus`'s quiet-gap timeout
treating that multi-packet burst as one reply (see "Wireless mode with lerobot calibration"
below).

**lerobot-compatible wireless bridge** (`host/wireless_serial_bridge.py`): a PTY-based
transparent serial bridge that turns each write to the PTY into a `MSG_HUB_RAW_RELAY`
round trip through the Hub. lerobot's own `FeetechMotorsBus`/`DynamixelMotorsBus`
(`lerobot-calibrate`, `lerobot-teleoperate`, etc.) talk to a `wireless`-mode node with no
lerobot code changes; point `--robot.port`/`--teleop.port` at the printed PTY path. Validated
on hardware: 15/15 ping+position-read round trips through the PTY using the real
`scservo_sdk`. This is the "replace the USB cable without changing the PC side" goal from §3.4,
achieved with one host-side shim rather than none, since the C3 can only expose one USB serial
port (§3.4).

**A firmware bug found while building it: hardware RTS corrupts single-ID replies in
`HalfDuplexBus`.** With DIR on `UART_MODE_RS485_HALF_DUPLEX` (adopted for wired mode, §3.1),
directly-addressed instructions (ping, single-ID reads) sent through `HalfDuplexBus`'s
single-shot `write(request, len)` intermittently lost the first 1–2 bytes of the reply.
Broadcast and sync instructions never showed it, which is why earlier testing missed it. A
settling-delay theory was ruled out (a 2ms delay before listening changed nothing). A/B result:
0/20 correct replies with hardware RTS, 20/20 with software-driven DIR. `HalfDuplexBus` (used
by `wireless` mode and the `MotorProtocol` classes) therefore drives DIR with `digitalWrite()`
again. `wired` mode keeps RS485 mode, since its byte-by-byte drain write pattern has not shown
the problem, including a 12,000-transaction run (§3.1). Root cause unconfirmed. One candidate,
from a reading of ESP-IDF 4.4's UART driver (not verified against its source here): in RS485
half-duplex mode the TX-done ISR, not the hardware, deasserts RTS and also resets the RX FIFO,
so a reply that starts before the ISR runs could be driven over and discarded.

**Wireless mode with lerobot calibration (bench-validated 2026-10-13).** Setup: XIAO node in
`wireless` mode on a real SO-101 leader arm, XIAO Hub in `bridge` mode, lerobot talking to
`host/wireless_serial_bridge.py`'s PTY. Wired mode already passed the same tests. Wireless
initially failed sync_read about 2.5% of the time, the bridge crashed after a few hundred
reads, and `lerobot-calibrate` never got past homing. Seven separate problems, all fixed:

1. **Hub → PC: 64-byte responses stalled in the host** (`hub_mode.cpp`). A 6-servo × 2-byte
   sync_read response frame is 8 + 56 = exactly 64 bytes, one full USB full-speed packet. With
   no short packet to end the transfer, Linux's CDC driver held it until more data arrived, so
   it was delivered one request late. Raw captures showed the signature: 0 bytes for one
   request, then 128 bytes with the next. Hub counters ruled out the radio: of 400 relays, all
   400 were forwarded, delivered (ESP-NOW send callback), answered and written to `Serial`,
   but the PC received 389. Fix: when a burst of frames ends on a 64-byte boundary, the Hub
   appends one padding byte. The PC's `FrameDecoder` skips non-magic bytes between frames.
2. **Node: reply's first bytes lost at bus turnaround** (`HalfDuplexBus::sendRequest()`).
   Replies arrived missing servo 1's leading `0xFF`, and later its first 8 bytes. A servo
   answers ~10–15µs after the request's last stop bit. `Serial1.flush()` returned later than
   that, and so did busy-polling the UART idle flag with interrupts enabled, because a
   WiFi/USB ISR on the single core could land at the end of the transmission. Wired mode never
   showed this: it has no WiFi, and it uses its own RS485-mode turnaround (§3.1). Fix: the
   request's last ≤64 bytes are written straight into the hardware TX FIFO with interrupts
   masked, and stay masked until DIR is low and RX is open. That's register and GPIO writes
   only, ≤ ~0.6ms at 1Mbaud (80–500µs for lerobot's 8–50-byte requests).
3. **Bridge: concatenated requests crashed it** (`wireless_serial_bridge.py`). While a relay
   was slow, the SDK timed out and wrote its next request. One PTY read then returned several
   requests glued together (406 bytes), and `encode_raw_relay_request()` raised on the 242-byte
   cap. Fix: `split_packets()` splits PTY input into individual Feetech/Dynamixel 1.0
   (`FF FF ID LEN`) and Dynamixel 2.0 (`FF FF FD 00`) packets and relays them one at a time.
   Oversized requests are logged and dropped rather than raising.
4. **No retry, and no way to match a response to its request.** The remaining Hub → PC losses
   (~0.1–0.4%, cause not found) needed a retry. But a retried request's late response was then
   delivered as the reply to the SDK's *next* request (pings returned position-read replies).
   Fix: the PC puts a sequence number in the request's `header.timestamp_us`, and the node
   echoes it unchanged in its response (`HubRawRelayPacket`, `hub_client.cpp`). The bridge
   accepts only responses to the current request. Read-type instructions (ping, read,
   sync/fast-sync/bulk read) get up to 3 attempts of 15ms each. That fits lerobot's ~50ms
   reply timeout; the first version used 2, sized for the raw SDK's 34ms (see the teleop
   results below).
5. **Node: waited the full reply timeout for broadcasts nobody answers** (`node_mode.cpp`
   `expectsReply()`). A broadcast sync_write gets no reply, but the protocol-agnostic relay
   waited its full timeout for one. lerobot reads straight after a sync_write, so that read
   queued behind the wait and timed out (`test_sync_arm.py`'s servo-1 read-back failed every
   time). Fix: broadcast-ID (0xFE) instructions other than ping / sync read / fast sync read /
   bulk read return as soon as the request is sent (2.7ms round trip). A first attempt that
   cut every reply off after 3ms broke slow EEPROM writes (next item), so the check is based
   on the instruction, not on timing.
6. **Node and bridge: slow EEPROM write replies cut off.** An STS3215 acknowledges a
   value-changing EEPROM write quickly. A value-changing write that follows one closely is
   answered only after ~36–42ms (42–48ms relay round trip, measured). Same-value writes and
   reads stay at ~5ms. lerobot's `Homing_Offset` writes during calibration hit this every
   time, at 40–45.5ms. lerobot gives replies ~50ms (it patches the Feetech SDK's packet
   timeout, `lerobot/motors/feetech/feetech.py`; the raw SDK's is ~34ms). The node used to
   stop waiting at 20ms, and the bridge retried at 15ms, which sent a second write into a
   still-busy servo. Fix: the node waits up to 45ms for a reply. The bridge never retries
   writes and waits up to 48ms for them. **Margin is only ~2.5ms against lerobot's 50ms**:
   anything that makes a servo answer more slowly fails with "There is no status packet!".
7. **Node: bus transaction ran inside the ESP-NOW receive callback** (`hub_client.cpp`). That
   blocked the WiFi task for several ms per relay, against Espressif's guidance. The request is
   now copied to a single-slot buffer and handled from `loop()`. This made no measurable
   difference to the loss rate (the losses were item 1), but it is the correct structure.

One debugging pitfall: lost servo power produced the same "There is no status packet!" error
on every request (relay frames arriving with 0 reply bytes after the full timeout). Check the
servo supply before suspecting the link.

Results after all fixes, through the full lerobot path (SDK → PTY → Hub → ESP-NOW → node →
servos):
- 0 failures in 3,000 6-servo Present_Position sync_reads.
- 0 failures in 6,000 mixed sync_reads and single-ID reads.
- 200/200 sync_write + immediate read-back rounds.
- `test_sync_arm.py` 6/6 (five runs).
- 5/5 scripted `lerobot-calibrate` runs through homing (141 transactions each).
- A full interactive `lerobot-calibrate` of the SO-101 leader arm succeeded.

Typical relay round trips: 5ms single-servo, 7–9ms for a 6-servo sync_read.
`wireless_serial_bridge.py --verbose` logs every request with its round-trip time and reply,
which is how items 5–6 were found.

**Multi-node bridge and lerobot teleoperation (bench-validated 2026-10-13).** Each node now
reports its pinned role (Leader/Follower/Auto) in `HubRegisterPacket`, and the Hub returns it
in the node-list reply (10 bytes per node). `wireless_serial_bridge.py` serves every
registered node from one process over the Hub's single USB port. A single reader thread owns
the Hub port and routes each `MSG_HUB_RAW_RELAY` response by (node_index, echoed sequence
number) to the waiting request. Each node gets its own PTY and worker thread, so nodes don't
block each other. Each PTY also gets a stable symlink, `/tmp/cereb/<role>-<last 4 MAC
digits>`. The Hub's node list is re-polled every 5s, so late-registering nodes are picked up.
Validated with a Hub plus two XIAO nodes:
- Leader-arm suite unaffected while the other node served 1,750 requests concurrently (0/3,000
  and 0/6,000 failures).
- A node with no arm fails cleanly ("There is no status packet!" in 34ms) without stalling
  anything.
- `--node-index` filtering, the missing-index warning, and late registration after a Hub reset
  all behave as intended.
- PTYs and symlinks are cleaned up on Ctrl+C and SIGTERM.
- With an SO-101 follower arm on the second node, `lerobot-teleoperate` (leader → follower)
  ran successfully over wireless.

Only one bridge may run per Hub port: a second process on the same port steals replies (seen
on the bench). Operating commands are in README.md, "Using lerobot over wireless".

**Teleop reliability: retries are mostly slow responses, not lost frames.** The first real
`lerobot-teleoperate` session (two arms, 32Hz) died after 2.5 minutes: a follower
Present_Position sync_read missed both of its 15ms attempts. The bridge now counts what
happens to each attempt. Of 93 retries in a 5-minute teleop-equivalent load (65Hz, ~58k
relays), 87 were responses arriving 15-25ms after sending, just past the per-attempt timeout,
and only 3 were truly lost. So the Hub→PC path has latency spikes rather than meaningful
loss. Changes:
- Read-type requests get 3 attempts (45ms, inside lerobot's ~50ms). A late response to an
  earlier attempt is still accepted.
- Broadcast no-reply writes (teleop's sync_write) wait 15ms instead of the 48ms single-servo
  write timeout. A lost one no longer stalls the control loop (worst loop 55ms → 42ms), and is
  counted as "unconfirmed" rather than failed, since the SDK expects no reply.
- Per-retry log lines are `--verbose` only. By default the bridge prints a per-node summary
  every 60s (relays, retried as slow/lost, failed, unconfirmed) and every failure the SDK
  will see.

Result: about 111,000 relays across a 5-minute load test and a 6-minute real two-arm teleop
session, with 0 failed and 18 unconfirmed sync_writes. The leader node needed far more
retries than the follower (134 slow of 30k relays vs 19 of 81k), which points at that node's
radio path rather than the Hub; not investigated yet.

Bench note: STS3215 servos switch their torque on when they receive a Goal_Position write,
even writing their own present position. Test traffic that imitates teleop leaves the arms
torque-on, so reset Torque_Enable (address 40) afterwards. `host/test_sync_arm.py`'s docstring
previously claimed otherwise.

**Teleop mode with real SO-101 arms (bench-validated 2026-10-14).** Until now teleop had only
streamed mock data. It now drives two real SO-101s through `firmware/src/teleop/`:
`TeleopMesh` keeps the radio (pairing, streams), and a `TeleopArm` (`So101Arm`, or `MockArm`
for device_type MOCK) owns the arm. Bus I/O only happens in `loop()`; the ESP-NOW callback only
stores the latest pose.
- **Calibration from the servos:** lerobot-calibrate writes each joint's range into the servo's
  `Min/Max_Position_Limit` (`FeetechMotorsBus.write_calibration()`). Each node reads it back at
  boot (one sync_read) — on the bench both arms matched their lerobot JSON files
  (`leader_arm_1`, `follower_arm_r_1`) exactly. A joint whose range is empty or the factory
  0..4095 is reported as uncalibrated, and that arm doesn't stream.
- **Normalization** (`teleop/arm_calibration.*`, dependency-free): lerobot's
  `_normalize` / `_unnormalize` range modes (body −100…100, gripper 0…100; drive_mode is 0 for
  Feetech). It travels as int16 hundredths. `host/teleop_tests/compare_teleop.py` runs lerobot's
  own `FeetechMotorsBus` on every raw value of every joint: ≤1 tick from lerobot, also for the
  full leader → wire → follower chain against lerobot-teleoperate's float path.
- **Bus:** IDs 1–6. The leader does one sync_read of Present_Position; the follower one
  sync_write of Goal_Position plus one 6-byte sync_read of Present_Position/Velocity/Load
  (contiguous registers 56–61). The new `feetech::buildSyncReadPacket` /
  `buildSyncWritePacket` / `parseSyncReadReplies` are byte-identical to scservo_sdk's
  GroupSyncRead/GroupSyncWrite (`compare_teleop.py`). Sign-magnitude decoding follows lerobot's
  encodings table (bit 15 for position/velocity/goal, bit 10 for load).
- **Leader:** torque off on pairing; reads and sends its pose every 20ms.
- **Follower, on pairing:** lerobot `SOFollower.configure()` with torque off and EEPROM
  unlocked: position mode, P/I/D 16/0/32, gripper Max_Torque 500, Protection_Current 250,
  Overload_Torque 25, 50ms apart for EEPROM commits. Then goal = present, torque on, EEPROM
  locked. Then a soft start: each joint's goal moves toward the leader by ≤20 ticks per 20ms
  (~88°/s) until every joint has caught up, then direct tracking.
- **Follower, every 20ms:** applies the newest pose, then reports state.
- **Link drop:** the follower holds its last position with torque on (operator's choice over
  torque-off, since an SO-101 dropping under gravity can hit things). Re-pairing re-runs the
  setup and soft start.
- **Packets, protocol version 3:**
  - `TeleopPosePacket`: normalized hundredths, sent truncated to joint_count (23 bytes for an
    SO-101).
  - `TeleopFeedbackPacket`, 50Hz (was load/speed only at 10Hz): per joint `TeleopJointState`
    {position (normalized hundredths), load (signed, raw −1000…1000), speed (signed, raw
    steps/s)}, 47 bytes for an SO-101. The leader still caches load/speed *magnitudes* for the
    Host-PC torque-feedback path.
  - Version 2 introduced the normalized format; version 3 made load/speed signed.
- **ESP-NOW budget:** both 50Hz streams together use roughly 15% of the channel at ESP-NOW's
  1Mbps rate.
- **Bench results** (two XIAO nodes on SO-101s, XIAO Hub in monitor mode,
  `host/teleop_monitor.py`):
  - Pairing, setup and soft start took about 0.7s from boot.
  - Both streams ran at 50/s with 0 missed packets over 20s+ runs, 2–3ms node-to-node round
    trip, 0 arm errors.
  - Joints not being moved tracked within about 1 normalized unit; a joint being moved shows
    up to about 10 units in the monitor, mostly the gap between when the monitor samples the
    two arms.
  - Link drop (leader ESP32 reset mid-run): the follower held every joint exactly for 6s, then
    re-paired, soft-started and resumed.
- **Not done yet:** a LEAP Hand teleop arm (16 Dynamixel joints), degrees mode, a faster
  re-pair than the 6s liveness timeout, and long-session numbers.

**Controller mode (bench-validated 2026-10-13, LEAP Hand; removed in 0.8.0; its crawl came back
as a dashboard action, 2026-12-02: [configuring.md](../guides/configuring.md#actions-the-leap-hand-crawl)).** `node_mode` `CONTROLLER` plus a
`controller_action` setting (`CerebSettings`, NVS key `ctrlact`). The dashboard shows the
Action dropdown only in Controller mode and lists only the actions for the selected arm type.
- **Actions:** `LEAP_CRAWL` (sync gait) and `LEAP_CRAWL_WAVE` (wave gait), both for
  `LEAP_HAND`. Each is a port of `LEAP_Hand_API/python/leap_hand_walk.py --mode walk` (with
  `--sync` for `LEAP_CRAWL`), with `--cycle-period 1`.
- **Gait math:** `controller/leap_crawl_gait.{h,cpp}`, dependency-free like the packet code,
  so it is checked natively against the reference: `host/controller_tests/compare_leap_crawl.py`
  runs the reference's own `build_pose_deg` / `_to_real_radians` / `slew_limit` through the same
  32-step ramp, 30s of crawl at 50Hz, and 1.5s move to stand. Both gaits match **tick-for-tick
  from the open hand** (1,607 steps × 16 motors); from a curled start pose they differ by at
  most 1 tick (0.09°), float32 vs float64 rounding in the ramp.
- **Packets:** `compare_dxl_packets.py` checks every packet the mode sends (torque, operating
  mode, P/I/D gains, current limit, goal-position sync_writes, position read) **byte-for-byte**
  against `dynamixel_sdk`, the library LEAP_Hand_API drives the hand with.
- **Runtime** (`controller/controller_mode.cpp`): a non-blocking state machine: idle →
  configure (as `LeapNode.__init__`: current-based position mode, P/I/D 600/0/200, 0.75× on the
  side joints, current limit 350) → ramp to the open hand (32 × 30ms) → crawl 30s → move to the
  standing pose (`hold_thumb_pose()`'s pose, 1.5s, same 400°/s slew limit) → hold, torque on.
  - Nothing moves at power-on. It starts on a short BOOT press (50ms–1s) or `start` over USB
    serial. `stop` or a short press during a run goes to the stand step.
  - Other serial commands: `relax` (torque off), `check` (read position/goal/torque/hardware
    error on every motor, changing nothing), `status`.
  - Two deliberate differences from the reference. Each motor's goal is set to its present
    position *before* torque is enabled, so a stale goal can't make a joint jump. The run ends
    in the standing pose instead of freezing mid-stride.
  - If any motor doesn't answer the initial read, it stops with torque off.
- **Bench results** (XIAO node on a LEAP Hand, 4Mbaud): ramp 1.0s → crawl 30.0s → stand 1.5s →
  holding, and the hand crawled.
  - Afterwards every motor's goal was exactly the standing-pose target, torque on, with no
    hardware errors. 14 of 16 motors were within 0.8° of it.
  - Thumb joints 13 and 14 sat 6–16° off, consistent with carrying the hand's weight at the 350
    current limit. Joint 14's target is also clamped at its limit.
  - At a 1s cycle, the leg's swing-back would need up to ~540°/s, so the 400°/s slew limit clips
    it, the same as in the reference.
- **Bring-up finding:** a run that ended with all servos at torque 0 and goal == present
  position on every motor turned out to be the hand's power supply switching off mid-run.
  X-series servos reset to that state at power-up. `check` shows these registers, which
  separates a power reset from a firmware problem.
- **A Dynamixel parser bug found here** (§7 Phase 2): `dynamixel2::parseStatusPacket()` had no
  status instruction byte (0x55), so every real reply was rejected. Fixed and now tested against
  Robotis' own published example status packet.

**Not yet exercised:** long teleoperation sessions and
their loop-rate/latency numbers over wireless, more than two nodes, and monitor mode's behavior
under heavier channel contention than the bench test's single idle teleop pair produced. The residual ~0.1–0.4% Hub → PC frame loss
(item 4) is still unexplained. The read retry absorbs it, but an unretried write that hits it
fails.

## §6.5 Configuration Mode responsiveness

**Configuration Mode responsiveness fix.** Connecting to a board's SoftAP and using its
dashboard both felt noticeably sluggish. Root cause: Configuration Mode ran `WiFi.mode(WIFI_AP_STA)`
and called `g_mesh.begin()` so ESP-NOW pairing could happen *while configuring* — but the
dashboard's own debug JSON dump that used to show live pairing status was removed earlier this
session, so nothing in the current UI actually needs that anymore. `AP_STA` concurrent mode
means the chip's single radio has to time-slice between the AP's beacon/HTTP duties and the
STA-side ESP-NOW beaconing, which is a well-known source of exactly this kind of sluggishness.
Fixed by switching Configuration Mode to `WIFI_AP` only and skipping `g_mesh.begin()` entirely
there (`main.cpp`) — `WebGateway` still gets a valid `TeleopMesh*`, just never-begun; its
read-only accessors (`role()`, `isPaired()`, etc.) safely return their default field values,
and nothing displayed today depends on live mesh state during configuration.

**A real bug found while implementing this fix, not a pre-existing one:** the first attempt
only removed `g_mesh.begin()` from `setup()` but left `g_mesh.update()` running every `loop()`
tick in Configuration Mode. Since `update()` still tries to `broadcastBeacon()` via
`esp_now_send()` regardless of whether `begin()` ever ran, this spammed `E (...) ESPNOW: esp
now not init!` continuously — and, confirmed on hardware, destabilized the SoftAP enough to
break its own DHCP server (NetworkManager logs showed WiFi association completing in under a
second every time, but the DHCP lease request timing out after the full 45-second timeout,
repeatedly). Fixed by also removing the `g_mesh.update()` call from Configuration Mode's
`loop()` branch.

**End-to-end A/B measurement says the AP_STA/ESP-NOW theory above was wrong** — or at least not
the dominant factor. Flashed the exact pre-fix commit (`WIFI_AP_STA` + working `g_mesh.begin()`/
`update()`, no bug) to a bench board as a clean baseline, measured 20x `/api/status` requests,
then reflashed the fixed (`WIFI_AP`-only) build and repeated the identical measurement:

| | min | avg | max |
|---|---|---|---|
| Baseline (`WIFI_AP_STA` + ESP-NOW) | 154ms | 809ms | 4899ms |
| Fixed (`WIFI_AP` only) | 136ms | 916ms | 5002ms |

Statistically indistinguishable — the fix did not reduce the occasional multi-second stalls.
Initial WiFi association/DHCP was fast either way too (~1.2s in both), so that specific
complaint ("slow to connect") wasn't reproduced cleanly in this test either.

A finer-grained `curl` timing breakdown (`time_connect` vs `time_starttransfer`) on the fixed
build pinned the big stalls specifically to the **TCP connect phase**, not server-side request
processing — e.g. `connect=1.04s` while every fast request's connect phase was 1-30ms. ~1s (and
in the original 20-request run, ~2s/~4-5s) land suspiciously close to classic TCP SYN
retransmission timeout multiples (RFC 6298's default initial RTO), consistent with occasional
SYN packet loss at the link layer rather than anything the ESP32 firmware controls. Given this
project has already independently documented the bench's external USB WiFi adapter
(an RT5370) as repeatedly flaky (losing SoftAP visibility, needing `managed no`/`yes`
cycling, going `DORMANT`/`NO-CARRIER`) across this entire session, the adapter itself — not
Cereb's firmware or WiFi mode choice — is the more likely source of these specific stalls.
**The `WIFI_AP`-only change is still kept** (it's a real, harmless simplification that removes
genuinely pointless ESP-NOW activity with no current purpose), but it did not by itself fix the
reported slowness — see below for the actual root cause.

**Root cause, found by isolating the bench down to a single powered board.** With the other two
boards physically unplugged entirely (no ESP-NOW traffic anywhere, nothing else on channel 1 at
all), the same measurement on the one remaining board dropped to essentially zero stalls: 0 of
37 requests over 500ms, min/avg/max of 8/18/32ms (versus 809-916ms avg and 4-5s max stalls with
all three boards live). This pointed squarely at channel-1 RF contention from the *other* boards'
Run-Mode ESP-NOW traffic — not the USB WiFi adapter (the previous conclusion above, now
superseded) and not AP_STA vs AP-only (both measured identically once all three boards were live
again).

**The actual mechanism:** every Cereb board's ESP-NOW traffic is fixed to channel 1 (the Hub and
every registered node, Cereb_spec.md section 5's Safety Interlock 2) — and before this fix,
Configuration Mode's SoftAP was *also* forced onto channel 1 (`esp_wifi_set_channel(1, ...)` ran
unconditionally in `main.cpp`, regardless of mode), even though it no longer runs any ESP-NOW of
its own. Every other live board's heartbeat/status traffic was therefore sharing the same
physical channel as the board being configured, causing exactly the kind of occasional
collision/retry that manifests as multi-second TCP stalls.

**Fix:** `esp_wifi_set_channel(1, ...)` now only runs in Run Mode (`main.cpp`); Configuration
Mode's `WebGateway::begin()` instead scans and picks its own channel (`selectQuietestChannel()`,
`web_gateway.cpp`). Channel 1 is excluded from candidacy outright, not just avoided if a scan
happens to show it busy — critically, Run-Mode Cereb boards run no AP at all (STA/ESP-NOW only),
so their channel-1 traffic is **completely invisible to `WiFi.scanNetworks()`**; a scan can only
ever see *other* ordinary access points (ambient home/office WiFi, or another Cereb board's own
Configuration Mode SoftAP). A first version only excluded the literal channel-1 candidate and
scored the rest by exact-channel AP count, which picked channel 2 — right next to the fleet's
channel 1 — and still saw occasional stalls (2 of 38 requests over 500ms, max 2.19s), since
2.4GHz channels 5MHz apart still overlap substantially at ~20-22MHz of actual signal width.
Fixed by (a) adding a synthetic weight to channel 1's own count before scoring, so nearby
channels inherit a penalty from a contention source the scan can't directly see, and (b) widening
the overlap-considered window from +/-2 to +/-4 channels, matching the classic 1/6/11
non-overlapping triad (5 channels apart is where real 2.4GHz overlap actually ends, not 2). This
version reliably picked channel 6 on the bench.

**Final measurement, channel 6 vs. the fleet's channel 1, all three boards live:**

| Condition | avg | max | requests >500ms |
|---|---|---|---|
| All 3 boards sharing channel 1 (2 runs) | 672-809ms | 4.9-5.0s | 4/20 each |
| Isolated (only 1 board powered, nothing else on channel 1) | 18ms | 32ms | 0/38 |
| Channel-separated, naive scoring (picked channel 2) | 327ms | 2.19s | 2/38 |
| Channel-separated, final (picked channel 6) | 438ms | 2.54s | 6/38 |

Channel separation gives a real, substantial improvement over sharing channel 1 with the rest of
the fleet — roughly halving average latency and cutting severe-stall frequency — but doesn't
fully reproduce the isolated test's zero-stall result. The remaining occasional stalls on both
channel-separated runs are most plausibly ordinary ambient 2.4GHz congestion (each scan during
this investigation saw 13-15 *other* nearby networks on the bench's actual office/apartment
environment, not a lab-clean RF environment) rather than anything Cereb's own fleet or firmware
still controls — the single-run channel-2-vs-channel-6 comparison isn't a clean enough sample to
say one picked channel outperformed the other; a larger repeated-trial measurement would be
needed to separate that from ordinary run-to-run environmental noise. The core, now-confirmed
finding stands regardless: avoiding the fleet's own channel-1 ESP-NOW traffic during
configuration is a real and worthwhile fix, implemented and kept.

## §7 Development & Bring-Up Plan

Bench hardware: three ESP32-C3 boards, USB-connected (two nodes plus a Hub, §3.4), in both
SuperMini-style and Seeed XIAO variants (§2.3), with SN74AHC126N buffer circuits on
perfboard/breadboard, a real SO-101 arm (STS3215) and a real LEAP Hand (XC330). Phases 1 and
1.5 were built before the buffer ICs arrived, which is why the build split cleanly at the
motor bus.

### Phase 1 — Wireless & Web Layer (complete; no buffer IC needed)
* `teleop_mesh.cpp`: ESP-NOW peer discovery, the pairing state machine (§5) end-to-end between
  the two boards, `TeleopPosePacket` streaming, heartbeat/timeout handling.
* `web_gateway.cpp`: SoftAP bring-up, the embedded dashboard, `/api/status` and `/api/devices`,
  and the HTTP-to-ESP-NOW gateway proxying to the second board.
* `motor_bus.h`'s `MotorProtocol` interface and `MockMotorProtocol` (§6.3): gives the above two
  layers real (if fake) position data to work with, and lets the interface boundary itself get
  shaken out before real protocol implementations exist.
* `Cereb/host/bridge.py`: the actual Host PC side of §4.1's torque-feedback loop, using
  `MockMotorProtocol`'s synthetic load/speed data the same way the rest of Phase 1 uses its
  synthetic position data — real pipeline end to end, fake telemetry underneath.
* Exit criteria: two boards pair over ESP-NOW, stream mock pose data leader→follower, the web
  dashboard on one board shows live (mock) telemetry for both, and `bridge.py` closes the
  torque-feedback loop against a Leader (§4.1.1) — all met and bench-validated.

### Phase 1.5 — ESP-NOW Hub Bridge (§3.4; complete; no buffer IC needed)
* Implemented and bench-validated (§3.4.1, §4.2.3): Hub firmware (originally a separate
  `hub_firmware/` project, now `firmware/src/mesh/hub_mode.cpp`, §6.5),
  `firmware/src/mesh/hub_client.{h,cpp}` (new), Run Mode / Configuration Mode split
  (`settings_store.h`'s `configured` flag, `main.cpp`), `Cereb/host/hub_serial.py` and
  `bridge_hub.py` (new), Node↔Hub and PC↔Hub clock sync (§4.2.3, new).
* Exit criteria: Hub registers both nodes over ESP-NOW independent of their existing direct
  teleop-peer pairing — **met**. `bridge_hub.py` runs the actual torque-feedback loop over this
  transport end to end, reusing `bridge.py`'s computation unchanged — **met**. All three links
  (PC↔Hub, Hub↔Node, Node↔Node) latency-measured — **met** (§4.2.3).
* Direct node-to-node pose streaming staying unaffected by Hub presence/absence — the central
  design goal (§3.4) — **met**, after root-causing and fixing a real data race this exposed
  (§4.2.3, `TeleopMesh::checkPeerTimeout()`'s unsynchronized `millis() - last_peer_rx_ms_`
  read, worse under the Hub's added traffic but present regardless of the Hub's existence).
  Bench-confirmed: zero false disconnects over 60 continuous seconds with the Hub active.

### Phase 2 — Motor Bus (in progress; buffer ICs on hand)

**Status: the bus is electrically validated against real servos in `wired` and `wireless`
modes. The `MotorProtocol` register-map classes are not yet validated.** Bring-up history:

* **Echo removal** (§2.3): the RX gate (2OE) moved from hardwired 3.3V to a GPIO driven
  complementary to DIR, removing the self-echo and its fragile discard logic. The same change
  fixed a `wired`-mode turnaround bug: the relay waited `kQuietGapUs` (2ms) of host silence
  before re-enabling RX, but an STS3215 replies in ~10–15µs, so every reply was missed. RX now
  re-enables as soon as `Serial1.flush()` returns. Pins were remapped for perfboard layout, and
  RX got a pull-up.
* **DIR timing**: `wired` mode binds DIR to UART1's RTS (`UART_MODE_RS485_HALF_DUPLEX`, §3.1).
  `HalfDuplexBus` reverted to software DIR after that mode corrupted single-ID replies (§6.5).
* **Intermittent sync_read loss, traced to wiring** (SO-101, XIAO board, `wired` mode). After
  any single-ID instruction, multi-servo sync_reads with requests of 13+ bytes (5–6 servo IDs)
  got no reply at all, or replies from only the first one or two servos. This persisted while
  back-to-back sync_reads kept failing, and recovered after ~100–200ms of idle. Shorter
  requests always worked. This broke `lerobot-calibrate` with "There is no status packet!".
  Ruled out on the bench:
  - Firmware TX: an echo capture showed the request leaving byte-exact.
  - Firmware RX: byte counters showed the UART simply never received the replies.
  - USB framing: requests split across USB packets still worked.
  A scope capture showed the data line's high level climbing above the buffer's 3.3V supply
  during each transmission (to ~4.8V across a 14-byte request), and the idle level ratcheting up
  across consecutive transactions instead of returning to 3.3V. That points to a poor ground
  or signal connection. After the wiring was probed and reseated, every test passed: 300/300
  sync_reads across four register sets, 300/300 interleaved with single-ID reads, and
  `host/test_sync_arm.py` 6/6. This was on RS485-mode firmware, and on a software-DIR build
  tried during the same investigation. The fault was most likely a marginal contact on a data or
  ground wire. That isn't proven, since the scope probing itself may have reseated it. If this
  symptom comes back, check the XIAO GND ↔ servo-supply GND path and the data wire's
  connection first.
* **Configuration Mode always uses an all-Mock profile.** Bringing up a real `MotorProtocol`
  there started UART1, which stopped the SoftAP from coming up reliably. `wired` mode also
  prints nothing to `Serial`, since status text was splicing into live passthrough bytes.
* **LEAP Hand baud rate**: `DEVICE_LEAP_HAND` defaults to 4,000,000 (matching the official
  LEAP Hand API) rather than the inherited 1,000,000. The baud rate is now also a dashboard
  setting (§6.4).
* **Hardware results**:
  - `wired`, single STS3215: 30/30 ping+read at zero inter-request delay (`host/test_wired_motor.py`).
  - `wired`, full SO-101: 6/6 servos through `GroupSyncRead`/`GroupSyncWrite` (`host/test_sync_arm.py`).
  - `wired`, full LEAP Hand: 160/160 ping+read across 16 servos at 4 Mbps (`host/test_leaphand.py`).
  - XIAO board: 10/10 in `wired` mode.
  - `wireless`: 15/15 through the lerobot PTY bridge (§6.5).
* **Still open:** the `MotorProtocol` classes (`FeetechSTSProtocol`/`DynamixelP2Protocol`,
  used by `teleop` mode) have not been run against real motors, and nor has the
  Leader→Follower pose stream driving real servos. `kResponseTimeoutUs` (10ms) is still a
  placeholder. Intermittent Hub↔`wireless`-node registration was investigated and parked: both
  sides were confirmed to be on channel 1, so it is not a channel mismatch. Wireless mode is
  more reliable on the XIAO, likely because of its external antenna (§2.3).

* **Pure packet logic** (`firmware/src/motor/feetech_packet.h/.cpp`,
  `firmware/src/motor/dynamixel_packet.h/.cpp`) — deliberately dependency-free (no `Arduino.h`), so it
  compiles and runs natively on the dev machine, independent of the ESP32 toolchain or real
  hardware. Covers: Feetech's checksum (sum, inverted, truncated to one byte), Dynamixel's
  CRC-16 and byte-stuffing, and packet building/parsing for both.
  - **Natively tested** (`host/protocol_tests/test_packets.cpp`, `g++ -std=c++17`, no
    PlatformIO/ESP32 toolchain involved): checksum/CRC values cross-checked against an
    independently-written second implementation of the same formula, full instruction/status
    packet round-trips, corrupted-payload rejection, and Dynamixel's byte-stuffing/destuffing
    round-tripped against a payload deliberately crafted to contain the one sequence that
    triggers it (`FF FD FD`) — a case this project's own real payloads (small position/current
    values) will essentially never hit on their own, so it needed a synthetic test to be
    checked at all.
  - **Real mistake caught by this process, worth recording:** the first Dynamixel CRC-16
    attempt used the commonly-seen *reflected* form of polynomial 0x8005 (0xA001, LSB-first --
    i.e. plain CRC-16/ARC). It's a real, correctly-implemented algorithm (independently
    confirmed against the standard CRC-16/ARC check value for `"123456789"`, `0xBB3D`) — just
    the wrong one for this protocol. Checked against Robotis' own published example packet
    (`FF FF FD 00 01 03 00 01 19 4E`), it produced `DA 65`, not `19 4E`. The correct form is
    MSB-first/direct, no reflection, same polynomial — confirmed by matching that exact
    example byte-for-byte. Exactly the kind of mistake that would otherwise have shipped
    silently and only surfaced once real hardware arrived to fail against.
  - **A second one, found only on real servos (2026-10-13, LEAP Hand):** `parseStatusPacket()`
    assumed a status packet has no instruction byte. Real Protocol 2.0 status packets are
    `FF FF FD 00 | ID | LEN(2) | 0x55 | ERROR | params | CRC(2)`. The parser read `0x55` as the
    error and returned the real error byte as the first param, so a 4-byte read came back as 5
    "params" and every motor looked silent. The native test passed because it built its status
    packet with the same wrong layout. Fixed (the parser now requires the 0x55 byte), and
    `test_packets.cpp` now also parses Robotis' published example ping status
    (`FF FF FD 00 01 07 00 55 00 06 04 26 65 5D`), whose CRC only checks out with the correct
    layout. `motor_protocol_dynamixel.cpp`'s expected reply length had the same off-by-one.
* **Register maps and half-duplex transactions** (`firmware/src/motor/motor_protocol_feetech.cpp`,
  `firmware/src/motor/motor_protocol_dynamixel.cpp`, `firmware/src/motor/half_duplex_bus.h/.cpp`) —
  implemented against `PIN_MOTOR_BUS_TX/RX/DIR/RX_ENABLE` per the section 2.3 schematic.
  DIR toggles the TX-side buffer and RX_ENABLE gates the RX-side buffer off while
  transmitting, so there's no echo to discard. `HalfDuplexBus` is exercised on real servos via
  `wireless` mode. The register-map classes on top of it are not yet bench-confirmed (see
  above). Also flagged in-code: Dynamixel's
  `setTorqueLimit()` writes to `Goal_Current`, a raw motor-specific current-control register,
  *not* the 0-1000 per-mille scale `MotorProtocol::setTorqueLimit()`'s own doc comment
  promises (true for Feetech's analogous register, not for Dynamixel's) — passed through
  unconverted rather than guessing a scaling factor, pending a real max-current constant this
  project doesn't have a field for yet.
* Swap `MockMotorProtocol` for the real implementations behind the same interface — Phase 1's
  wireless/web code should need no changes at all at this point, which is the actual test of
  whether the interface boundary in §6.3 was drawn in the right place. (Code-level swap already
  works: `motor_bus.cpp`'s factory already returns the real classes for their device types,
  unchanged by this work.)

## Full chip erase vs plain reflash (moved from troubleshooting.md, 2026-12-01)

*(Originally from the spec, §7; the short version is in
[troubleshooting.md](../guides/troubleshooting.md#full-chip-erase-vs-plain-reflash).)*

Observed repeatedly throughout this phase's bench testing: a plain `pio run -t upload`
(overwrites only the app partition) reliably correlated with unreliable node-to-node pairing
on the *next* boot; a full `esptool.py erase_flash` followed by reflashing reliably produced
clean, stable pairing every single time it was tried. Dug into why, since "just always erase"
is a workable rule of thumb but an unsatisfying one without a mechanism.

**Ruled out:** NVS partition exhaustion from accumulated entries across many reflash cycles —
this was the first hypothesis, tested directly by adding an `nvs_get_stats()` diagnostic to
`main.cpp`'s boot log. Five consecutive plain-reflash cycles on the same board showed the
*exact same* entry count each time (`used=94 free=536 total=630`) — flat, not growing. NVS
updates its small, fixed set of keys (our own `settings_store.h` namespace, plus whatever the
WiFi driver itself persists) in place rather than accumulating unbounded cruft, so this isn't
the mechanism.

**Best-supported explanation found:** RF/PHY calibration data. Per
[Espressif's own RF Calibration guide](https://docs.espressif.com/projects/esp-idf/en/stable/esp32c3/api-guides/RF_calibration.html),
the WiFi stack defaults to **partial calibration** — reusing calibration data cached in NVS
from a previous boot — unless one of a few specific conditions forces a **full** recalibration:
the NVS partition doesn't exist, was erased, the MAC address changed, the PHY library version
changed, or the stored calibration data is corrupt. `firmware/platformio.ini`'s partition tables
(`min_spiffs.csv` on 4 MB boards, `default_8MB.csv` on the C5; `default.csv` before the move to
Arduino 3.3) have no separate dedicated `phy_init` partition, so this calibration
data lives inside the same 20KB `nvs` partition as everything else. A plain app-only reflash
satisfies *none* of the full-recalibration trigger conditions, so the chip keeps reusing
whatever calibration data happened to get cached — potentially from an earlier firmware
iteration, a different test setup, or just an imperfect partial calibration pass, with no way
for the application to know. A full chip erase wipes that cached data unconditionally, forcing
a fresh full calibration on the next boot. Espressif's documentation doesn't quantify exactly
how much worse a stale partial calibration performs versus a fresh full one, so this is the
best-supported mechanism found, not a proven, measured one — but it directly explains the
observed pattern, it's consistent with the NVS-entry-count experiment above not showing growth
(calibration data is also just overwritten in place, not accumulated), and a secondary
contributor compounds it: nothing in this firmware ever calls `WiFi.persistent(false)`, so
Arduino-ESP32's default `WIFI_STORAGE_FLASH` mode also writes WiFi driver state to this same
NVS partition on every single boot (confirmed by grepping the firmware source), another path by
which stale/accumulated state could persist across plain reflashes but not a full erase.

**Practical upshot (now in [getting-started.md](../guides/getting-started.md#building-and-flashing-from-source)):** always `erase_flash` before reflashing during bring-up
and bench testing. This hasn't been tested as a targeted fix (e.g., calling
`esp_phy_erase_cal_data_in_nvs()` explicitly, or `WiFi.persistent(false)`) since a full erase is
cheap and already reliable — worth revisiting if a non-destructive fix becomes worth the effort.

**Confirmed the trigger is "any boot without a prior full erase," not specifically reflashing.**
While bench-testing the BOOT-button Configuration Mode re-entry (§3.4.1), a plain software reset
(triggering the chip's RTS/DTR reset line, no reflash at all) on one already-running, previously
paired node left both it and its peer stuck "unpaired, beaconing" for 30+ seconds with no
pairing handshake completing — the same symptom a plain reflash produces, from an action that
never touches flash contents at all, only the running calibration state. A full `erase_flash` +
reflash of both boards immediately produced clean, sub-2-second pairing again. Consistent with
the RF/PHY calibration explanation above (a software reset doesn't erase NVS either, so it also
only qualifies for partial, not full, recalibration) and further evidence against the
NVS-entry-exhaustion hypothesis (a reset obviously can't grow NVS usage at all).
