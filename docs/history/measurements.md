# Measurements

Latency, synchronization and reliability results, with the conditions they were measured in. Newer
results (e.g. long teleop runs) are added at the end with their date.

File paths and script names are as they were when each part was written; the current layout
is in [CONTRIBUTING.md](../../CONTRIBUTING.md#where-things-live) (`host/*.py` moved into `host/cereb/`,
`host/tests/` and `host/experiments/`; the C++ tests into `firmware/test/native/`).

## Measuring latency (`host/experiments/measure_latency.py`)

```bash
python3 host/experiments/measure_latency.py --port /dev/ttyACM2 --samples 20 --listen-seconds 15
```

This reproduces the numbers below: a PC↔Hub serial ping/pong, plus each registered node's
Hub↔Node round trip (read from telemetry the node already computes on-device). Node↔Node
latency isn't visible from the Hub's serial port — read it from a node's own
`round_trip_us=` status line directly, as shown above.

### Results (bench-measured, §4.2.2–§4.2.3 below)

| Link | Typical | Notes |
|---|---|---|
| **Node ↔ Node** (direct ESP-NOW) | ~2.0–3.5ms | Unaffected by the Hub's presence — this is the safety-critical pose-streaming path and is deliberately kept off the Hub entirely (§3.4). |
| **Hub ↔ Node** (ESP-NOW) | ~2–19ms typical, occasional spikes to ~40ms | See "Why is Hub↔Node slower?" below. |
| **PC ↔ Hub** (USB serial) | ~0.5–2ms typical, occasional spikes to ~8ms | Sub-millisecond best case; USB-CDC + the Hub's single-core scheduling account for the rest. |
| **PC ↔ Node** (WiFi/HTTP, `bridge.py`'s transport) | 20ms typical, but with frequent outliers into the hundreds of ms and occasional multi-second stalls | Known unresolved issue — not fixed, see below. This is *why* the Hub transport exists. |

**A real bug found and fixed along the way:** early PC↔Hub measurements consistently showed
~100ms round trips, suspiciously matching whatever `pyserial` read timeout was configured.
Root cause: `pyserial`'s `read(size)` blocks up to the timeout *waiting to accumulate `size`
bytes*, not "return as soon as anything arrives" — requesting a 256-byte chunk for a ~24-byte
reply reliably waited out nearly the full timeout every time. Fixed in `hub_serial.py` and
`bridge_hub.py`, both of which had this independently. True PC↔Hub latency is sub-millisecond.

### Why is Hub↔Node slower than Node↔Node?

The *best case* is actually identical — both links see a ~2–3.5ms floor, confirming the
underlying ESP-NOW mechanics are the same either way. What differs is how often an individual
exchange needs a retry, and that tracks with how busy each side is, not a fixed hardware
difference between the two physical boards. Correlating round-trip time with *role* rather
than node index, over a 25-second sample:

| | avg | max |
|---|---|---|
| LEADER's Hub↔Node heartbeat | ~12.2ms | 25.5ms |
| FOLLOWER's Hub↔Node heartbeat | ~8.1ms | 19.0ms |

The Leader is consistently worse, and the Leader is also the side sending `TeleopPosePacket` at
50Hz — five times the Follower's traffic rate — so its radio and CPU are simply busier at any
given moment, making its own Hub-heartbeat exchanges more likely to collide or need a retry.

Even the idler Follower's Hub↔Node link still runs hotter than Node↔Node's tight ~2–3.5ms,
though. That's because the Hub is a single shared contention point serving *two* node
relationships at once (status pushes + heartbeats from both nodes), roughly double the
aggregate traffic any one node handles for its single peer relationship — more total radio
activity funneling through one point raises the statistical chance that any given exchange
needs a retry.

**What is the retry interval?** ESP-NOW unicast sends that don't get a layer-2 ACK are retried
by the underlying WiFi driver, not the application — Espressif doesn't fully document the exact
timing, but community investigation of the actual radio behavior found retries attempted across
multiple PHY data rates (2 tries at 6Mbps, 2 at 2Mbps, 7 at 1Mbps) spanning roughly 20ms total
before giving up ([hackaday.io](https://hackaday.io/project/161896-linux-espnow/log/154698-how-esp-now-really-works)),
while a separate [esp-idf GitHub issue](https://github.com/espressif/esp-idf/issues/9383) cites
up to 5 retransmissions as the practical ceiling, with no application-level way to configure or
disable it. Neither source is official Espressif documentation of the mechanism — only "roughly
how it behaves in practice." This lines up well with what was actually measured here: raw
samples cluster into a "fast" group (a few ms, no retry needed) and a separate "slow" group
(15–30ms, consistent with one or more ~20ms retry attempts), rather than a smooth continuous
spread — exactly the bimodal shape a retry-or-not mechanism would produce, not continuous RF
noise.

This isn't a bug like the pairing race condition fix below — it's the structural cost of
consolidating two independent links through one relay point, landing hardest on whichever side
is busiest. It's well within usable range for telemetry (tens of ms, not seconds). The two
available levers to reduce it further, if needed: lower the Hub status-push rate below 5Hz
(`firmware/src/mesh/hub_client.cpp`'s `kStatusIntervalMs`), or accept that the Leader's heartbeat to
the Hub will always run a bit hotter than the Follower's given its 50Hz pose duty.

## From the spec: §4.2.1 Phase 1 Implementation Status (validated on hardware)

What's actually built and bench-tested today (`teleop_mesh.cpp`) is the **Leader↔Follower**
half of the three-way sync, carried over the existing ESP-NOW `HeartbeatPacket` — the
PC↔Leader half (over the UDP control channel) is not yet implemented, so "PC as time
authority" above is the end target, not the current state. Mechanically, each paired unit
sends a ping on a 1Hz cadence (`sendHeartbeatPing`) and the peer replies once
(`sendHeartbeatReply`); the math is standard Cristian's-algorithm/NTP-style:

* T1 — pinging unit's local `micros()` at send time (`HeartbeatPacket.header.timestamp_us`,
  the initial ping, identifiable by `echo_timestamp_us == 0 && peer_receive_timestamp_us == 0`)
* T2 — peer's local `micros()` when that ping arrives (`peer_receive_timestamp_us` in the
  reply)
* T3 — peer's local `micros()` when it sends the reply (`header.timestamp_us` in the reply)
* T4 — pinging unit's local `micros()` when the reply arrives (read fresh in
  `applyHeartbeatOffset`, not transmitted)
* `clock_offset_us = ((T2-T1) + (T3-T4)) / 2`, computed independently by whichever side
  initiated that particular ping. The result is signed as *peer's clock minus my own clock*:
  positive means the peer's `micros()` counter reads further ahead than mine.
* `uint32_t` subtraction is done before an explicit cast to `int32_t`, so a `micros()`
  wraparound (every ~71.6 minutes) mid-exchange still yields the correct signed delta, the
  same convention used for `sequence_id` comparisons elsewhere.

Bench validation (two ESP32-C3 boards, flashed a few seconds apart, then left running and
paired): Leader reported an offset of roughly **-24.19M µs**, Follower reported roughly
**+24.19M µs** — equal magnitude, opposite sign, exactly as the formula above predicts for
two independently-booted clocks. The ~24 second magnitude itself is just the real-world gap
between when each board was flashed/reset (since `micros()` counts from each board's own
boot), not measurement error; the thing being checked here is that both sides agree on the
*size* of that gap, which confirms the round-trip math and the wraparound-safe signed
arithmetic are both correct. `[status]` log lines on both boards updated this value every
2s as expected during the test.

## §4.2.2 Measured Latency (Phase 1 bench results)

**PC↔arm time sync is not implemented.** Only the Leader↔Follower half above exists; nothing
lets a Host PC timestamp be compared against an arm's `micros()`. This matters directly for
what's measurable below: without it, a PC↔arm round trip can't be split into one-way
"arm→PC" and "PC→arm" legs with confidence — that split needs synchronized clocks on both
ends, same reason the arm-to-arm exchange above exists. Only round-trip numbers are reported.

* **Arm-to-arm (ESP-NOW), via `TeleopMesh::roundTripUs()`:** new instrumentation derived from
  the same heartbeat exchange as the clock offset — `(T4-T1) - (T3-T2)`, i.e. total elapsed
  time at the ping's own clock minus the peer's self-reported turnaround, leaving pure network
  transit time in both directions combined. Exposed via `/api/status`'s `round_trip_us` field.
  Measured **~2.0–2.5ms typical** (e.g. 30 samples: min 2011µs, avg 2500µs, max 5305µs) when
  the attached unit isn't simultaneously busy serving HTTP to the Host PC. This is somewhat
  higher than the original spec's 1.0–2.0ms figure (that figure was the general published
  ESP-NOW spec, not a bench measurement) but the same order of magnitude.
* **PC↔arm (HTTP, `GET /api/status`):** highly variable — typical case 20–50ms, but frequent
  outliers into the hundreds of milliseconds and occasional multi-second stalls (one run: avg
  305ms, max 3.45s over 30 samples). `WiFi.setSleep(false)` was added to `main.cpp` (modem
  sleep is a well-known source of exactly this symptom) but did **not** eliminate the
  instability, so the dominant cause wasn't isolated — plausibly the bench's USB WiFi dongle
  (a budget RT5370-chipset adapter) rather than the arm firmware itself. Left in regardless:
  it's a correct thing to disable for a latency-sensitive application and a real (if partial)
  contributor either way.
* **A significant architectural finding, not yet addressed:** repeatedly polling a unit's HTTP
  server can degrade *that same unit's* arm-to-arm heartbeat round trip dramatically — one
  bench run attached to the Follower measured an average arm-to-arm round trip of **2.14
  seconds** (max 2.48s), versus ~2.3ms attached to the Leader moments before and after.
  `WebServer::handleClient()` runs synchronously inside `loop()`; on the single-core ESP32-C3
  (no second core to offload to, unlike dual-core variants) a slow or retrying HTTP connection
  blocks everything else in `loop()` for its duration, including the ESP-NOW heartbeat
  processing this round-trip number depends on. This is a real risk for any deployment that
  leans on tight teleop latency while a Host PC is also actively polling over HTTP, and is
  flagged here as follow-up work (candidates: an async HTTP server library, request
  timeouts/rate-limiting, or simply polling less aggressively than `bridge.py`'s current
  default) rather than fixed in this round.

## §4.2.3 Hub-Era Synchronization and Latency (bench-validated, with one open issue)

With the Hub Bridge (§3.4) in place, there are now three independent links, each with its own
sync story:

* **Node↔Node (direct ESP-NOW, unchanged):** the original §4.2 heartbeat exchange, untouched by
  any of the Hub work. **Confirmed still correct** with the Hub active and registered: bench
  round trip ~2.0–4.9ms (avg ~3.2ms) across a 15-second sample, versus ~2.0–2.5ms with no Hub
  present (§4.2.2) — a modest increase, consistent with the two nodes now also handling Hub
  registration, a 10Hz status push, and a 1Hz Hub heartbeat on top of their existing
  traffic, sharing the same channel and the same single core. Still clearly functional.
* **Node↔Hub (new, implemented this round):** previously did not exist at all — an earlier
  assumption that this "already worked" was incorrect; `HubStatusPacket` only carried the
  node's own timestamp one-way, with no reply, hence no offset. Now implemented
  (`MSG_HUB_HEARTBEAT`, reusing `HeartbeatPacket`'s exact T1–T4 layout and math from §4.2, node
  always initiating since the Hub never needs to query a node): bench round trip ~1.9–5.3ms
  across both registered nodes, reported continuously via `HubStatusPacket`'s new
  `hub_clock_offset_us`/`hub_round_trip_us` fields.
* **PC↔Hub (new, implemented this round):** a framing-layer-only ping/pong
  (`kFrameMsgPcPing`/`kFrameMsgPcPong`, deliberately outside config.h's `MessageType` enum since
  it never touches ESP-NOW), same offset/round-trip formula applied to the PC's own
  (arbitrary-origin, non-wrapping) monotonic clock against the Hub's `micros()`. Bench round
  trip, corrected methodology (see below): **~0.56–1.4ms, avg ~0.9ms** — at or better than
  §3.4's original ~2–5ms estimate, and nowhere near WiFi/HTTP's variability (§4.2.2).
* **A measurement-methodology bug, caught and fixed before it produced a wrong conclusion:**
  the first several rounds of PC↔Hub ping testing consistently showed ~100ms round trips —
  suspiciously exact and reproducible across three different configured timeouts (0.1s→~100ms,
  0.01s→~10ms, 0.001s→~1ms observed, each just above the configured value). Adding
  `Serial.flush()` after the Hub's writes didn't change it, and the pattern persisted even
  immediately after a Hub reboot with no node traffic yet — ruling out both the Hub firmware
  and node-traffic congestion as the cause. Root cause: `pyserial`'s `read(size)` blocks up to
  the port's configured timeout *waiting to accumulate `size` bytes*, returning early only once
  that many have arrived — it does not mean "return as soon as anything is available." The test
  script was calling `ser.read(256)` for replies that are only ~24 bytes, so it reliably waited
  out nearly the entire timeout every time. Confirmed via a pure blocking read
  (`timeout=None`, 1 byte at a time): true round trip is sub-millisecond. Fixed in
  `hub_serial.py` (`measure_pc_hub_latency()`) and `bridge_hub.py`'s main loop (which had the
  same bug independently, reading a fixed 256-byte chunk per iteration instead of
  `ser.in_waiting`) — worth remembering for any future serial-timing code in this project.
* **A reliability issue, found while running `bridge_hub.py` end-to-end — root-caused and
  fixed.** Node-to-node teleop pairing was observed cycling through §5's liveness-timeout/
  re-pair loop noticeably more often with the Hub actively registered than without, frequently
  enough in one run to freeze `bridge_hub.py`'s displayed load for seconds at a time. First
  mitigated with three contention reductions (Hub ANNOUNCE throttled to every 5s once at least
  one node is registered instead of forever at 1s; node status push lowered 10Hz→5Hz; Hub
  heartbeat lowered 1Hz→0.5Hz; liveness timeout widened 3.5x→6x) — these measurably helped but
  did not fully resolve it (still ~1 false disconnect per 4–8s in bench testing). Added targeted
  `Serial.printf` instrumentation at the exact failure point and found the real cause: a genuine
  data race, not generic congestion. `checkPeerTimeout()`'s `millis() - last_peer_rx_ms_` reads
  two separate memory locations; the ESP-NOW receive callback (a different FreeRTOS task, which
  can preempt between any two instructions even on this single core) can write a *newer*
  `last_peer_rx_ms_` in the gap between those two reads. When that happens, the stored
  "last received" timestamp ends up later than the "now" snapshot already taken, the unsigned
  subtraction wraps to ~`UINT32_MAX` (confirmed directly in the debug output: `delta=4294967295`
  immediately after a fresh pairing), and that instantly exceeds the liveness timeout — firing a
  false disconnect at the exact moment the peer is *most* active. This explains why it got worse
  under the Hub's added traffic: more packets flowing means more chances to land in the race
  window, not fundamentally more "contention." Fixed by reading the stored timestamp first and
  `millis()` second (critical for correctness: this ordering alone guarantees the subtraction
  can't go negative, since a race can only make the stored value look *older*, never newer, than
  a `millis()` read strictly afterward), plus a `portMUX_TYPE` critical section around every
  read and write of `last_peer_rx_ms_` for defense in depth. **Bench-confirmed fixed:** zero
  false disconnects over 60 continuous seconds with the Hub active (previously multiple per
  minute), and a full `bridge_hub.py` run showed smooth, continuously-updating load values with
  no freezes. The three traffic-reduction mitigations were left in place since they're
  reasonable on their own merits, even though they turned out not to be the actual fix.
* **30-minute soak test, all four links simultaneously** (`host/long_run_test.py`, two nodes +
  Hub, both nodes paired with each other and registered with the Hub throughout):
  **zero pairing drops, zero Hub registration losses, zero Hub liveness timeouts** across the
  full 1800 seconds — confirms the fixes above hold up over a much longer window than the
  60-second bench check that originally validated them. Latency, by link (n≈900 samples each):
  PC↔Hub avg 3.6ms (range 0.5–7.6ms); Hub↔Node avg 17–38ms depending on node (range 3.7ms–213ms);
  Node↔Node avg 26–33ms (range 2.0ms–189ms). The much higher max/avg-to-min ratios on the
  Hub↔Node and Node↔Node links versus PC↔Hub are consistent with shared-channel contention from
  continuous traffic (board1's 50Hz `TeleopPosePacket` stream in particular) rather than any
  further bug — nothing broke, but this is real, measured variance to design around (e.g. when
  picking control-loop rates or timeouts elsewhere), not a number to assume away. PC↔Node isn't
  directly measurable (no ack on the Hub→node command path) — reported as the sum of the PC↔Hub
  and Hub↔Node averages for the same node (~21–42ms), labeled an estimate, not a real measured
  round trip.
* **Per-mode latency experiments** (V2 architecture, §6.5): `host/experiment_teleop_monitor.py`
  and `host/experiment_wireless_bridge.py`. Found and fixed two real, independent bugs in the
  process, both worth keeping regardless of this specific experiment's outcome:
  - **`FrameDecoder` (PC↔Hub serial framing, `serial_framing.cpp`) could get stuck mid-frame
    forever.** `resync()` was only ever called from inside `update()` itself (a bad magic-byte
    match, or an implausible declared length) — with no more bytes arriving, nothing could
    trigger it. Confirmed on hardware: a 258-byte `MSG_HUB_RAW_RELAY` request (the largest
    frame this project sends) got truncated before completing (see next bullet), wedged the
    decoder waiting for payload bytes that would never arrive, and every subsequent frame's
    bytes — including completely unrelated later requests — got silently absorbed into that
    abandoned parse instead of starting fresh. Fixed with `FrameDecoder::tick()`, called every
    `loop()` iteration independent of whether bytes arrived that tick: if stuck mid-frame for
    more than `kStaleFrameTimeoutMs` (200ms), resync. A real robustness gap in framing code that
    predates V2, only surfaced now because raw relay is the first message type ever large
    enough to risk hitting it.
  - **Arduino-ESP32's native USB-CDC defaults to a 256-byte RX buffer** (`HWCDC::begin()`), and
    a full `HubRawRelayPacket` frame is 258 bytes (250-byte payload + 8 bytes of framing
    overhead) — 2 bytes over, silently truncated before `loop()` ever sees the rest. This is
    what was wedging the decoder above. Fixed with `Serial.setRxBufferSize(512)` before
    `Serial.begin()` in `main.cpp`, with real headroom instead of barely clearing the one known
    worst case.
  - **Update: the UART is re-enabled in `wireless` mode.** Everything in this bullet describes
    the pre-hardware state. Once the real AHC126 circuit (with its RX pull-up) was wired up, the
    floating-pin condition went away and `wireless::begin()` calls `HalfDuplexBus::begin()`
    again (commit 44fc805). The history is kept below because the floating-RX finding still
    applies to any board with nothing attached to the bus.
  - **Root-caused, and the UART deliberately disabled in `wireless` mode until real hardware
    is available.** The registration instability above (cycling every 6–8s, `hub_round_trip_us`
    frozen for several consecutive heartbeat cycles each time) is caused by `wireless` mode
    bringing up `Serial1` (the motor-bus UART, `HalfDuplexBus::begin()`) at all -- confirmed by
    disabling that one call and observing **zero** registration drops over a 30-second bench
    run where the unmodified code reliably dropped several times. Not about active bus traffic
    (no raw-relay requests were sent during this test, no real motor is attached) — just having
    the UART peripheral configured and idle was enough to destabilize WiFi/ESP-NOW's own Hub
    heartbeat on this single-core chip. Leading mechanism: `PIN_MOTOR_BUS_RX` floats with
    nothing physically attached yet (no AHC126, no real bus), and a floating high-speed (1Mbps
    default) UART RX input is a classic noise antenna -- spurious bit transitions misread as
    start bits generate RX interrupts that compete with WiFi for CPU time on this single core,
    something a stable, driven line (a real bus) wouldn't produce. An internal pull-up on that
    pin (holding the idle-high UART line steady instead of floating) was tried first and
    measurably reduced the drop rate but did **not** eliminate it (4 drops in 40s versus the
    original ~6-8s cycle, bench-confirmed) — a real, confirmed contributing factor, but
    evidently not the whole story.

    Given the relay functionality can't be meaningfully exercised without a real motor/AHC126
    anyway (Phase 2, currently blocked), and connection stability matters more than a feature
    that doesn't yet have anything to talk to, `node_mode.cpp`'s `wireless::begin()` no longer
    calls `HalfDuplexBus::begin()` at all -- the UART is simply never brought up. Confirmed on
    hardware: **zero registration drops over a full 60-second run**, `hub_round_trip_us`
    continuously updating with real, varying values throughout. `HalfDuplexBus::transact()`/
    `transactVariable()` both check `serial_ != nullptr` and fail safe (return false/0) rather
    than crash if a `MSG_HUB_RAW_RELAY` request somehow arrives anyway -- confirmed on hardware:
    the node stayed alive and kept reporting healthy heartbeats immediately after receiving one.
    Hub registration, the raw-relay wire protocol, and status reporting are all otherwise fully
    intact; only the actual motor-bus I/O is switched off, so re-enabling it later (`git revert`
    on that one line, or restore the call once real hardware removes the floating-pin condition
    outright) is a small, well-isolated change. `teleop` mode's node-to-node link and `bridge`
    mode's own registration logic do not bring up `Serial1` at all and were not observed to have
    this problem — `wireless` mode remains the only one affected, and `wired` mode's own
    `Serial1` use is intentionally left alone (it never runs WiFi/ESP-NOW traffic at all in that
    mode, so there's nothing for this specific interaction to destabilize).
  - **Results actually collected, with the above caveat for the `wireless`-mode numbers**:
    - Teleop + Monitor (40s), **corrected** — see below: Node↔Node avg 4.9–5.6ms (min ~2ms, max
      10–14ms, n=21–23), squarely back at this project's established no-Hub teleop baseline
      (§4.2.2) and nowhere near the ~42ms first reported here. Monitor↔PC avg 1.3ms (n=40,
      range 0.6–3.9ms). Node↔Monitor isn't a round trip (monitor never replies) — capture rate
      was the relevant metric, confirmed matching real send rates again (pose ~81/s reflecting
      50Hz plus likely retransmission duplicates, feedback 9.7/s against a 10Hz source,
      heartbeat 5.3/s).
    - **The original ~42ms Node↔Node figure above was a measurement-script bug, not a real
      effect of monitor mode** — caught after a user correctly pointed out that a purely
      passive listener shouldn't be able to affect node-to-node latency at all, which is right:
      `monitor` mode never transmits anything, so there's no physical mechanism by which it
      could. `experiment_teleop_monitor.py` opened its three serial ports with `timeout=0.05`
      and read with `s.read(2048)` — the exact pyserial batching bug this project had already
      found and fixed once, in a *different* script (`experiment_wireless_bridge.py`'s
      PC↔Hub/raw-relay numbers earlier in this same section), just never carried over here.
      Requesting far more bytes than a single status line actually is, with a nonzero timeout,
      meant every read blocked for up to the full 50ms; three ports read in sequence each loop
      iteration meant up to 150ms per pass, throttling how often the script actually drained
      anything. Fixed the same way as before: `timeout=0` (non-blocking, return immediately
      with whatever's available). A reminder of the broader lesson already written down after
      the first time this exact mistake was made: any new serial-timing test script in this
      project needs to use the same safe pattern from day one, not rediscover the bug script by
      script.
    - Wireless + Bridge (50s), **corrected** — see below: both nodes reconfigured into
      `wireless` mode and re-registered against the now-stable (UART-disabled) Hub, then
      `experiment_wireless_bridge.py` rerun end-to-end. Node↔Hub avg 7.9ms (min 2.2ms, max
      23.6ms, n=28, from the node's own heartbeat); Hub↔PC avg 4.4ms (min 0.4ms, max 5.8ms,
      n=50); Node↔PC (the raw relay round trip, PC→Hub→Node→Hub→PC) avg 56.0ms (min 28.0ms,
      max 113.4ms, n=25) — markedly higher than the other two links; **root-caused below**, not
      an ESP-NOW effect. Node↔Node is N/A by design (pairing is disabled in `wireless` mode —
      confirmed no node-to-node ESP-NOW channel exists in this mode at all).
    - **Root cause of the Node↔PC raw-relay gap**: not ESP-NOW hop time, not Python-side
      polling, not FreeRTOS loop scheduling — it's the Hub's native USB-Serial-JTAG link being
      slow to physically transmit the ~258-byte `HubRawRelayPacket` frame (header + max-size
      243-byte payload + checksum) back to the PC, versus the few-byte heartbeat/ping-pong
      frames the other two links use. Confirmed via temporary on-device `micros()`
      instrumentation (added, measured, then reverted — not committed): Hub's PC-request-decode
      to `esp_now_send()` forward took ~150–300us; Hub's ESP-NOW-response-received to
      queue-dequeue took ~60–100us; the `writeFrame()` call encoding/queuing the ~258-byte
      response onto `Serial` took ~80–1000us. Total firmware-visible processing across both
      ESP-NOW hops and all serial encoding: under ~1.5ms — nowhere near the observed 28–113ms.
      Separately, a client-side busy-poll test (no `time.sleep()` at all, to rule out the host
      script's own 5ms poll interval) still reproduced the same ~28–32ms floor, and split it
      cleanly: the *first* byte of the Hub's reply arrived at the PC in ~1.8ms (confirming the
      ESP-NOW round trip itself is fast, consistent with Node↔Hub's own ~8ms figure), but the
      *remaining* ~250 bytes of that same frame took another ~26–31ms to fully arrive. That
      gap scales with frame size, not with anything ESP-NOW- or CPU-scheduling-related, and
      lines up with `HWCDC.cpp`'s default 256-byte TX ring buffer (`framework-arduinoespressif32/
      cores/esp32/HWCDC.cpp`, `setTxBufferSize(256)` in `begin()`) — the same default-256-byte
      sizing that already caused the earlier USB-CDC RX truncation bug (section 6.5) — being
      fed a 258-byte frame that sits right at that boundary. Effective observed throughput
      (~258 bytes / ~28ms ≈ 9.2 KB/s) is consistent with ESP32-C3's native USB-Serial/JTAG
      controller being a simple console-oriented peripheral, not a high-throughput USB-CDC bulk
      endpoint implementation — small control messages (heartbeats, ping/pong) pay no visible
      penalty, but a near-max-size ESP-NOW-relay frame does.
    - **Fix applied**: the 258-byte size itself was never necessary for a typical small
      motor-bus command — the real defect was that `HubRawRelayPacket` requests/responses were
      always sent at the full fixed-struct size (`sizeof(response)` in `hub_client.cpp`'s
      `MSG_HUB_RAW_RELAY` handling) and the host test script padded every request out to the
      full 242-byte capacity (`experiment_wireless_bridge.py`'s `build_raw_relay_request()`),
      regardless of how much actual data either side had. Changed the node's ESP-NOW response
      send to `sizeof(PacketHeader) + 2 + response.data_len` (actual length only, not the
      padded struct) and removed the host script's padding; both ends already handled
      variable-length incoming data correctly (`hub_client.cpp`'s request parsing, `hub_mode.cpp`'s
      PC→node forwarding), so no other code needed to change. The 243-byte unfragmented ceiling
      is unchanged for the rare large command — only the common small-command case stops
      paying for bytes it doesn't use. Rerun (50s) after the fix: Node↔PC raw relay avg dropped
      from 56.0ms to **14.4ms** (min 28.0ms→5.5ms, max 113.4ms→27.3ms, n=25) — now in the same
      ballpark as Node↔Hub (8.9ms) + Hub↔PC (4.8ms) combined, exactly as expected once the
      frame is no longer paying the USB-Serial-JTAG transfer cost for 250 unused bytes.
      Confirmed this fix is specific to `wireless` mode's raw-relay path — `wired` mode has no
      framing/struct at all (pure byte passthrough), and `teleop` mode's packets
      (`TeleopPosePacket`/`TeleopFeedbackPacket`/`HeartbeatPacket`) are small, purpose-built,
      fixed-content structs already sized to their actual joint-count payload, not a generic
      padded byte-relay buffer, so neither mode had this problem to begin with.
      **Verified the 243-byte ceiling is genuinely intact after the trim**, not just
      smaller-request latency: sent requests of 0, 6, 100, and the full 242-byte max size
      end-to-end through the Hub — all returned `RELAY_OK` with a correctly trimmed 8-byte
      response (no real motor bus yet, so `data_len=0` on every reply) and RTTs in the normal
      6–32ms range, no corruption or truncation at the max size; a 243-byte (one over cap)
      request still correctly triggered `RELAY_ERR_TOO_LARGE` rather than being silently
      accepted or crashing anything.
    - **The earlier Wireless + Bridge figures above (Node↔Hub 14–30ms, Hub↔PC 1–5ms, Node↔PC
      not enough samples) were collected while the registration-instability bug (this section,
      above) was still present or being diagnosed, not a measurement-script bug — the script
      itself (`experiment_wireless_bridge.py`) already used the correct non-blocking
      `timeout=0` read pattern at the time. Once the UART-disable fix made the Hub connection
      stable, a fresh rerun was needed rather than a code fix, matching the pattern established
      for the Teleop + Monitor correction above except that this one was a real environmental
      confound, not a script bug.
    - Wired mode: Node↔Node is N/A by design (no ESP-NOW at all). Node↔PC latency was not
      measurable when this experiment ran (no motor, no AHC126). Real servos now reply correctly
      through it (§7 Phase 2), but no latency number has been collected yet.

---

## Long teleop run (2026-10-14)

Two SO-101 arms in teleop through firmware 0.3.0, monitored by a `monitor` Hub with
`teleop_monitor.py --log --quiet` for 6 hours (08:12-14:12), arms static:
poses 32 missed (0.003%), feedback 52 missed (0.005%), 76 seconds with any miss, never more
than 2 in one second; follower within 0.44 (normalized units) of the leader on every joint.
An earlier 6.8-hour run by the user: 102 poses and 36 feedback missed.

## Firmware 0.4.0 regression check (2026-10-15, XIAO boards)

Teleop 0 missed in 2 minutes, max gap 0.55. Wireless: 12,000 read-only sync_reads, 0 failed,
39 retried (0.32%, was 0.45%), median 7.1 ms. Wired: 12,000 sync_reads, 3 failed, the same
with the previous firmware on the same leader arm.

## Waveshare Bus Servo Driver HAT (A), first bring-up (2026-10-16)

Firmware 0.4.0 (`ws-bus-servo-hat-a`, protocol 4) on an ESP32-D0WD-V3 HAT driving the SO-101
leader arm; C3 XIAO follower and Hub.

- Flash over USB (CH343) with no buttons; dashboard and `/api/info` correct; OTA to app1
  confirmed. Opening the CH343 port resets the HAT (auto-reset circuit), like the C3 boards.
- Wired, 1 Mbaud: servos 1-6 ping and read; 12,000 read-only sync_reads, 0 failed, p50 3.2 ms,
  p99 3.3 ms, max 6.0 ms (the C3 on the same arm: 3 failed).
- Wireless through the Hub: 3,000 read-only sync_reads, 0 failed, p50 7.9 ms, p99 16.7 ms,
  max 32 ms.
- Teleop with the HAT as leader, C3 follower: paired, 50 poses/s, feedback for every pose after
  pairing, 0 arm errors, round trip ~4.5 ms (occasionally 7-8 ms); the user confirmed the
  follower follows. Supply voltage below 9 V not yet tested.

## LEAP Hand over wireless mode (2026-10-16)

XIAO C3 node on a LEAP Hand (16 XL330-M288, 4 Mbaud), Hub in bridge mode, `cereb-wireless-bridge`,
dynamixel_sdk sync read of Present_Position (16 x 4 bytes, 240-byte reply).

| | failed | median | p99 |
|---|---|---|---|
| before | 30 / 1,000 | 17.6 ms | 34.6 ms (SDK timeout) |
| bridge retry wait scaled by servo count | 24 / 1,000 | 14.3 ms | 34.6 ms |
| + node returns on packet count | 25 / 1,000 | 12.0 ms | 34.6 ms |
| + node re-reads a short reply | 5 / 5,000 | 12.0 ms | 21.2 ms |

Read time is ~5.5 ms of relay plus ~0.5 ms per servo (the servos answer one after another).
Raw captures showed short replies cut at a servo boundary after 2-14 servos (11 in 500), not
fixed by a longer quiet gap: the rest of the chain never answered. Servos 1-3 had the factory
500 us Return_Delay_Time; set to 0 like the others.

## SO-101 regression after the LEAP Hand relay changes (2026-10-16)

Latest firmware on Hub (XIAO), leader (HAT A) and follower (XIAO), both nodes in wireless mode.
Read-only sync_reads of 6 servos through `cereb-wireless-bridge`: follower 12,000, 0 failed,
median 5.2 ms (7.9 ms before the changes), p99 8.6 ms; leader 3,000, 0 failed, median 6.0 ms.
`lerobot-teleoperate` leader -> follower over the Hub for 60 s: 36-40 Hz loop (25-28 ms), the
follower followed; bridge counted 0 failed relays (leader 2,496 relays: 9 retried, all slow
replies, 0 lost).

## Wireless gaps: radio rate and channel (2026-10-17)

30-minute read-only tests, leader and follower SO-101 on wireless nodes, both read ~40 Hz
through `cereb-wireless-bridge` (one try per read, like lerobot), Hub logging USB write times.

| Run | failed reads (leader / follower) | bridge retries (follower / leader) | notes |
|---|---|---|---|
| ch 1, 1 Mbps (a) | 2 / 1 | 119 / 317 | one ~100 ms gap on both arms at once |
| ch 1, 1 Mbps (b) | 72 / 44 | -- | one ~85 s burst; nodes' Hub round trip 14-50 ms meanwhile |
| ch 1, 6 Mbps | 3 / 11 | 192 / 490 | one ~3 min burst |
| ch 6, 1 Mbps | 128 / 56 | 702 / 1,296 | failures all through |

The Hub's longest USB write stayed under 1.6 ms: the gaps are on the radio, hitting both nodes at
once, in bursts (roughly hourly on this bench). 6 Mbps didn't help; channel 6 (busier WiFi) was
much worse than channel 1. Run (b) also exposed the bridge passing a late reply to the next read
(every read one behind afterwards), fixed in the bridge.

## Real teleoperation with items 1-2 (2026-10-19, firmware a555b38)

`lerobot-teleoperate` leader (HAT `9198`) -> follower (HAT `AEB0`), both wireless through the
Hub, calibrations `leader_arm_r_1` / `follower_arm_r_1`.

- quiet, 2 min: 35-39 Hz loop; no failed reads on either arm; 4,492 goal writes sent without
  waiting.
- simulated "SO-101 room" congestion, 1 min: completed without an error; loop 21 Hz (each
  relayed read slower); 1 failed relay on the follower in 1 min, which lerobot survived.

## Real teleoperation with streamed reads and broadcast goals (2026-10-19, broadcast streams, released in 0.6.0)

`lerobot-teleoperate` leader (HAT `9198`) -> follower (HAT `AEB0`), both wireless, read
streaming and broadcast goal writes on (bridge defaults).

| run | loop | errors | age of served replies (p50 / p99 / max) |
|---|---|---|---|
| quiet, 2 min | 60 Hz (master: 35-39 Hz) | 0 | -- |
| SO-101 room, 1 min | 59-60 Hz | 0 | -- |
| quiet, 30 s | 60 Hz | 0 | 16-22 / 41-48 / 70-79 ms |
| LEAP room (on after connect), 60 s | 60 Hz | 0 | 17-20 / 80-92 / 116-122 ms |

With LEAP-room congestion already on at connect, lerobot stopped on its one-off calibration
reads (not streamable, single try). With the first max-age default (2 periods, 34 ms at 60 Hz)
it also stopped after 10 s, on a relayed `Present_Load` read after two publishes in a row were
lost; the default is now 4 periods, at least 100 ms.

## Streamed-read rate (2026-10-19)

Streams ran slower than the client asked (follower 3 streams: ~95 publishes/s, leader 1 stream:
~23/s, for a 60 Hz lerobot loop). Not the motor bus: forced to a 3 ms period, a node published
367/s with one 6-servo stream and 546/s with three (~1.8 ms per sync read incl. node overhead;
3 x 60 Hz needs a third of that). The bridge had fixed each stream's period from the client's
first reads, which come slower while lerobot connects (25-44 ms). It now re-measures the
client's interval at every 1 s renewal and follows it (>20% change). Real teleop, 30 s, quiet:
all four streams went to 16 ms; follower 171 publishes/s, leader 55/s; served age p50 8 ms (was
16-22), p99 18-29 ms (was 41-48); 60 Hz, no errors.

## Write streams vs one-off writes (2026-10-19)

The bridge now treats a broadcast-ID write as a stream only when its instruction and address
repeat 3 times within 1.5 s; others wait for the node's acknowledgement. No-op test: 3 one-off
sync_writes + a 2 s 60 Hz stream -> 5 waited for and acknowledged (3 + the stream's first 2),
118 streamed. Real teleop: each lerobot startup sent 2 one-off broadcast writes, both
acknowledged; quiet 30 s 60 Hz, served age p50 8 / p99 24-29 ms; LEAP-room 60 s (on after
connect) 60 Hz, no errors, p50 11-12 / p99 56-58 ms.

## Latency benchmark: wired, wireless and paired (2026-10-28, firmware 2844dfa)

`host/experiments/bench_latency.py`, arms standing still, read-only (nothing written to a
servo). Leader: Waveshare HAT (A) (ESP32, CH343); follower: carrier v2 with a XIAO ESP32-C3;
Hub: XIAO ESP32-C3. Channel 1, 50 Hz, 1000 samples per run, 3 runs per row; median (p99, max).

| | Wired | Wireless, raw (`--no-stream`) |
|---|---|---|
| ping + 2-byte read, one servo (2 transactions) | 3.0 ms (5.0-5.6, 10) | 13.4 ms (23-26, 35) |
| 6-servo sync read, leader | 3.3 ms (3.4-4.0, 8) | 6.5 ms (12-13, 32) |
| leader sync read, then follower sync read | 5.8 ms (6.5-7.1, 10) | 12.0 ms (18-20, 29) |
| failures | 1 in 9,000 | 0 in 9,000; 17 retries in 12,308 relays |

With streamed reads (the bridge's default) the PC's reads return in 0.5-1 ms; the data is then
9 ms old at the median, ~20 ms at p99, 28-40 ms at most. PC <-> Hub USB ping: 1.1 ms average.

Paired, 5 min: radio round trip 3.0 ms (leader) / 3.6 ms (follower) median, p99 10-12 ms;
0.2% of poses lost. The follower applied the newest pose on its own 50 Hz tick, so a pose
waited 10.3 ms median, 20 ms p99, before it reached the servos.

Leader movement to follower goal, estimated from these parts (not measured end to end; it
needs a moving leader), with each loop at 50 Hz: wired ~13 ms average (~25 worst), wireless
~21 ms with streamed reads (~17 ms without), paired ~23-24 ms (~48 worst). Paired was the
slowest because two unsynchronized 50 Hz clocks (the leader's pose timer, the follower's tick)
each add 10 ms on average.

**Adjacent-channel pairing (found here).** A follower hops through the channels and stops on
the first one where it hears its leader. Neighbouring 2.4 GHz channels overlap, so that can be
the channel next to the leader's: leader on 11, follower stayed on 10 and received ~82% of
poses; the monitor Hub, on 11, missed ~35% of the feedback.

### After the fixes (same day, branch paired-latency)

- The follower writes each pose as it arrives. Its status line now times a pose from the
  ESP-NOW callback to the servo write done: **0.7 ms average, 4.9 ms max** (was 10 ms median,
  20 ms p99). Paired estimate: ~13-14 ms average, about the same as wired.
- Beacons, binds and Hub announces carry the sender's channel. Leader pinned to channel 6, two
  boots: the follower "heard the leader from channel 5; it is on channel 6 -- moving there",
  paired on 6, 0.5% of poses lost.
- Monitor Hub on Auto: it settled where it first heard the pair, and the follower (close to
  it) was heard several channels away: pair on 6, Hub on 2 or 10, ~60% of the feedback and 0
  poses captured. It also kept "losing" the pair on the right channel: `loop()` read
  `millis()` before `last_traffic_ms`, so a packet captured in between made the silence look
  like 49 days. Now it reads the timestamp first, and before settling counts packets 0.4 s on
  every channel until two rounds agree. Packets per 400 ms with the pair on 6: ch2 16, ch5 22,
  **ch6 43**, ch7 26, ch10 21. Captured, 60 s: pair on 6, 2972 and 2977 poses (99.3%); pair on
  11 (Auto), 2968; feedback 0 missed in all three. Before: 0-37% of poses.

## Arduino-ESP32 2.0.17 -> 3.3 (2026-10-28, branch `arduino3`)

Same bench, `bench_latency.py paired`, 60 s, Auto picked channel 1. HAT (A) leader, C5 carrier
follower with the SO-101 arm, C3 Hub monitoring. The C5 was already on 3.3; the leader and the
Hub moved.

| | HAT on 2.0.17 | HAT on 3.3 |
|---|---|---|
| Poses at the Hub (missed) | 2995 (4) | 2995 (8) |
| Feedback (missed) | 2999 (0) | 3002 (0) |
| Leader round trip, median / p95 | 2.63 / 5.6 ms | 3.21 / 7.6 ms |
| Follower round trip, median / p95 | 3.29 / 5.8 ms | 3.77 / 6.3 ms |
| Pose -> next follower feedback, median | 7.43 ms | 7.09 ms |
| Pose arrival -> servo write, avg | 0.43 ms | 0.39 ms |

- Round trips are ~0.5 ms longer with the HAT on 3.3 (the one board on the link that changed);
  pose -> servo and pose -> feedback are not.
- Back-to-back A/B, HAT flashed alternately (same bench, minutes apart): leader RTT median
  2.65 / 2.64 / 3.53 ms on 2.0.17 vs 3.21 / 2.98 / 4.25 / 3.38 ms on 3.3; follower RTT
  3.35 / 3.37 / 3.60 vs 3.77 / 3.72 / 3.99 / 4.16 ms, minimums 2.58-2.63 vs 3.05-3.64 ms.
- Where: not the air. The Hub sees the HAT's frames at the same rate (1 Mbps) and length (58 B
  heartbeat, ESP-NOW v2) on both cores. Not the HAT's transmit call (esp_now_send() ~85-100 us,
  send -> send-callback no slower) or power save (off). The Hub timed each responder's radio
  path as (reply on air - ping on air) - (T3 - T2), 2 min per build: HAT 2182 us avg / 1438 us
  min on 2.0.17, 2540 / 1524 us on 3.3; the C5, unchanged, 1382 / 1133 and 1295 / 1134 us in the
  same runs. So ESP-IDF 5.5 on the classic ESP32 adds ~0.36 ms on average, mostly as variable
  delay (+0.09 ms at the minimum), between the HAT's radio and its ESP-NOW callbacks. Its
  precompiled WiFi settings differ (dynamic instead of static TX buffers); WiFi IRAM
  optimisation is off on both cores.
- HAT wired mode on 3.3, read-only: 1000/1000 sync reads of the 6 leader servos, median 2.92 ms,
  p99 3.24 ms.
- CAN, C3 against C5 on 3.3: all checks pass once `can_bus::end()` waits before deleting the
  node (CHANGELOG).

### C3 carrier as the follower on 3.3 (2026-10-28)

The SO-101 follower arm on the C3 carrier, everything on 3.3 (master b6da086): HAT (A) leader,
C3 Hub monitoring, channel 1, `bench_latency.py paired`, 60 s.

| C3 follower | 2.0.17 (2026-10-28, channel 6 / 11) | 3.3 (channel 1) |
|---|---|---|
| Poses at the Hub (missed) | - | 2997 (3) |
| Feedback (missed) | - | 2999 (0) |
| Pose arrival -> servo write, avg / max | 0.64-0.7 / ~4.9 ms | 0.55 / 4.89 ms |
| Follower round trip, median | 3.6 ms | 3.35 ms |
| Leader round trip, median | 3.0 ms | 3.37 ms |
| Pose -> next follower feedback, median | - | 11.57 ms |

- The C3's own work is no slower on 3.3: pose -> servo ~0.1 ms faster, follower round trip no
  longer. The leader round trip's +0.37 ms fits the HAT's added radio delay above. The 2.0.17
  runs were on other channels, so the round trips aren't an exact comparison.
- Pose -> next feedback depends on how the two boards' 50 Hz cycles line up in a run (~7 ms in
  the C5 runs above), so it isn't a regression measure on its own.
- Wired mode, read-only, C3 carrier on 3.3: 1000/1000 sync reads of the 6 follower servos,
  median 1.87 ms, p99 2.44 ms, max 6.40 ms (HAT 2.92 ms, C5 1.16 ms on 3.3; no 2.0.17 C3 figure
  for the same read).
- 0 arm errors; the LED mode blink codes were checked by eye on 3.3.

## 5 GHz on two C5 carriers (2026-10-29, master 0cd1555 + the USB serial fix)

Two XIAO ESP32-C5 carriers, group 5 (away from the bench's group-0 boards), Auto channel: one
with the SO-101 follower arm, one without an arm. Every run first on 2.4 GHz, then on 5 GHz.

**Wireless mode:** the arm-less C5 as the bridge Hub, the arm's C5 as the node. The PC reads the
arm through `cereb-wireless-bridge --no-stream` (raw round trips), `bench_latency.py bus`, 1000
reads at 50 Hz, read-only.

| | 2.4 GHz (channel 1, 1 Mbps) | 5 GHz (channel 36, 6 Mbps) |
|---|---|---|
| Single read (ping + read), median / p99 | 11.17 / 19.33 ms | 5.89 / 7.25 ms |
| Sync read of 6 servos, median / p99 | 5.20 / 9.38 ms | 3.16 / 3.88 ms |
| Failed | 0 / 0 | 0 / 0 |

For reference, a C3 Hub with the C5 node on 2.4 GHz: 12.34 / 5.53 ms; the 2.0.17 bench (C3
Hub, 2026-10-28): 13.4 / 6.5 ms.

**Paired mode, radio only:** the arm-less C5 as the leader (no leader arm, so no poses: the
follower holds), the arm's C5 as the follower; heartbeat round trip from both boards' status
lines, 60 s.

| | 2.4 GHz (channel 1) | 5 GHz (channel 36) |
|---|---|---|
| Leader round trip, median (max) | 2.34 ms (12.68) | 0.68 ms (1.12) |
| Follower round trip, median (max) | 3.22 ms (11.57) | 0.79 ms (0.92) |

- 5 GHz is 3.5-4x faster on the radio round trip and far steadier: 6 Mbps instead of 1 Mbps,
  and channel 36 had no other network on it.
- Found on the way: on Arduino-ESP32 3.x a native-USB node on a PC port that nobody had open
  stalled up to 2 s per log line (USB serial "host backpressure"), so every wireless relay
  timed out -- 0 of 30 pings with the node's port closed, 23 of 30 with it open and read. Fixed
  (CHANGELOG); with the node's port closed afterwards, 30 of 30 and the results above.
- Not tested: a monitor Hub on 5 GHz (it needs a third C5), poses on 5 GHz (needs a leader arm on
  a C5).

### A XIAO ESP32-C5 as the Hub (2026-10-29)

A third C5 (bare module, `cereb-carrier-v2-c5` build) in place of the bench's C3 Hub.

- **Monitor, 2.4 GHz:** HAT (A) leader, arm-less C5 follower (poses only), channel 1, 60 s:
  2999 poses captured, 2 missed (C3 Hub, same setup: 3004, 0 missed). Settled on channel 1 after
  two probe rounds.
- **Monitor, 5 GHz:** C5 pair on channel 36 (the arm-less one leading, so feedback but no
  poses), Hub set to channel 36, 60 s: 2999 feedback captured, 0 missed; feedback gaps median
  20.00 ms, max 22.65 ms. The pair's round trip 0.68 / 0.79 ms. Not tested: Auto on 5 GHz.
- **Bridge, 5 GHz:** the arm's C5 as a wireless node (USB port closed), Auto picked 36:
  1000/1000 single reads, median 5.80 ms; 1000/1000 sync reads, median 3.15 ms.

## Radio probe: ESP-NOW capacity for wireless CAN (2026-10-29)

Two XIAO ESP32-C5s (the C5 carrier and the bare C5 Hub, about 30 cm apart) running
`firmware/experiments/radio_probe`, driven by `host/experiments/radio_probe.py`, 5 s per run
after a 1.5 s warm-up. Both directions stream at once; the hub also pings the node 100 times a
second, and the node echoes each ping at once. 2.4 GHz on channel 1, 5 GHz on channel 36 (the
office AP is on 10 and 44). Delivered = received / sent; `nomem` = the sender's ESP-NOW queue full.

Traffic shapes, as PiPER's 1,000 command and 3,040 feedback frames/s would travel (about 12 bytes
per CAN frame in binary): **5ms** node 200/s x 200 B, hub 200/s x 72 B (one packet per 5 ms
cycle each way); **1ms** node 1,000/s x 48 B, hub 1,000/s x 24 B; **cap-N** node N/s x 250 B.

| Band, rate | 5ms: delivered, ping p50/p99 | 1ms: delivered, ping p50/p99 | most 250 B packets/s carried |
|---|---|---|---|
| 2.4 GHz, 1 Mbps | 61% / 94%, 296 / 419 ms | 20% / 44% | ~110 |
| 2.4 GHz, 6 Mbps | 100%, 1.05 / 6.1 ms | 100%, 0.76 / 11.4 ms | ~1,550 |
| 2.4 GHz, 12 Mbps | 100%, 0.66 / 3.4 ms | 100%, 0.56 / 5.7 ms | ~2,700 |
| 2.4 GHz, 24 Mbps | 100%, 0.62 / 3.3 ms | 100%, 0.51 / 4.8 ms | ~3,950 |
| 5 GHz, 6 Mbps | 100%, 1.03 / 2.1 ms | 100%, 0.78 / 9.7 ms | ~1,590 |
| 5 GHz, 12 Mbps | 100%, 0.67 / 3.1 ms | 100%, 0.63 / 7.1 ms | ~2,700 |
| 5 GHz, 24 Mbps | 100%, 0.78 / 5.6 ms | 100%, 0.51 / 7.9 ms | ~3,990 |

- **1 Mbps can't carry a CAN arm:** PiPER's traffic in 5 ms packets is more airtime than the
  rate has (802.11b's long preamble and ACKs included); queues fill, packets are dropped and
  round trips reach 300 ms.
- **6 Mbps carries it with room:** one way it carries ~1,550 250-byte packets/s (each about 20
  CAN frames, ~31,000 frames/s); PiPER's feedback is 200 packets of 200 B, about an eighth of
  that, with the commands and pings the other way on top.
- **Fewer, larger packets beat many small ones:** the 1 ms shape (5x the packets, same frames)
  has 2-5x the p99 round trip, both boards contending for the air.
- **A band or channel change takes about a second to settle:** without the warm-up, the first
  run after `cfg` lost 22-41% and had 0.3-0.5 s round trips.
- Not measured: range. 6 Mbps OFDM is about 8 dB less sensitive than 1 Mbps 802.11b.

**Then the default on 2.4 GHz went to 6 Mbps.** SO-101 wireless reads, read-only, 1000 each, the
arm's C5 carrier as a wireless node (USB port closed) through the bare C5 Hub in bridge mode,
channel 1, same boards and build apart from the rate:

| Rate | single reads: median / p99 / max | sync reads: median / p99 / max | failed |
|---|---|---|---|
| 1 Mbps | 10.90 / 17.30 / 30.2 ms | 5.03 / 8.35 / 16.7 ms | 0 |
| 6 Mbps (run 1) | 5.95 / 10.29 / 24.3 ms | 3.11 / 6.03 / 15.7 ms | 0 |
| 6 Mbps (run 2) | 5.96 / 11.72 / 21.9 ms | 3.21 / 6.13 / 10.8 ms | 0 |

About half the latency, the same as 5 GHz at 6 Mbps (5.80 / 3.15 ms medians): the relay's
round trip is mostly airtime at 1 Mbps.

## Bridge latency: the PC side of wireless CAN (2026-10-29)

What a Python bridge adds on the PC (docs/wireless-can.md, section 1: the bridge's slcan PTY,
option A, vs slcan on the Hub's own USB, option B). `host/experiments/bridge_latency.py`, no
boards: three processes stand in for slcand + piper_sdk (1,000 command frames/s, 5 per 5 ms
cycle, one write each), the bridge (slcan on a PTY <-> batched `MSG_HUB_CAN_FRAMES` frames on a
pyserial port, as cereb-wireless-bridge does it), and the Hub's USB port (3,040 feedback
frames/s, one batch per cycle). Each frame carries its send time; 20 s per run, 1 s warm-up not
counted. **direct** = option B's PC side (client to the "Hub" tty speaking slcan); **bridge** =
option A's. USB and radio are the same in both and not included. Load = an extra bridge thread
computing that share of every millisecond.

| Path | Batch window | Load | PC -> Hub p50 / p99 / max | Hub -> PC p50 / p99 / max | Bridge CPU |
|---|---|---|---|---|---|
| direct | - | - | 0.16 / 0.47 / 3.2 ms | 0.30 / 0.56 / 3.0 ms | - |
| bridge | 0 | - | 0.42 / 0.80 / 1.5 ms | 0.71 / 0.97 / 2.8 ms | 11% |
| bridge | 1 ms | - | 1.47 / 2.01 / 2.4 ms | 0.64 / 0.93 / 3.1 ms | 10% |
| bridge | 1 ms | 30% | 1.47 / 1.90 / 7.2 ms | 0.53 / 1.05 / 3.3 ms | 37% |
| bridge | 1 ms | 90% | 1.96 / 3.29 / 4.7 ms | 1.01 / 2.49 / 3.4 ms | 93% |

- **The bridge costs about 0.3-0.4 ms,** median and p99, at ~10% of a core; no frame lost in
  any run. The direct path has Python at both ends too, so it overstates option B's PC side;
  the difference between the rows is the bridge.
- **A 1 ms window on the PC side buys nothing:** the five command frames of a cycle arrive in
  one read, so batches held 5 frames with or without it, and it added 1 ms. The design then
  flushed when the PTY was drained. Later, real piper_sdk through kernel slcan wrote its frames
  one by one, and the bridge got a 0.3 ms linger after the last frame instead
  (docs/wireless-can.md, section 4).
- **Load inside the bridge is the risk, and bounded:** a thread computing 90% of the time takes
  the p99 to 2.5-3.3 ms; at 30% the p99 doesn't move.
- **~3 ms maxima on the direct path too:** desktop Linux scheduling, not the bridge.
- Not yet run: the client on the real kernel slcan (`--socketcan IFACE`, needs `sudo slcand`).
- **Decision:** option A, for several CAN nodes on one Hub.

## Congested channel: loss and latency (2026-11-18, master dd52005)

How the radio link holds up when the channel is busy. Three boards on the bench, about 30 cm
apart: C5 carrier `34:7C`, C3 carrier `EE:BC`, C5 carrier `46:24`. Load came from two sources:
- **Synthetic:** a third board running `firmware/experiments/radio_probe` that broadcasts
  250-byte packets at a set rate. Broadcasts aren't acknowledged or retried, so the load is
  exactly what it sends. At 1 Mbps one packet is about 2.5 ms of air, so 100/200/300 packets/s
  is about 25/50/75% of the air, and 400/s saturates the channel. At 6 Mbps, 2,500/s
  saturates it.
- **Real WiFi:** the PC's traffic to the house router, as 2 ms pings of 1.4-8 kB.
  - 2.4 GHz: the RT5370 dongle on the house WiFi, channel 10, 100-650 pings/s.
  - 5 GHz: the PC's own WiFi, channel 44 at 80 MHz (covering 36-48), 1,100-1,700 pings/s of
    8 kB, about 70-110 Mbit/s each way.

Every row was run twice; ranges are the two runs.

### The real paired link (Cereb firmware)

C5 leader with its SO-101 (torque off, standing still), C3 follower whose arm didn't answer,
so it received poses but didn't stream feedback. Channel 1, 6 Mbps, 60 s per row.
**Delivered** is poses the follower received over poses the leader sent. **Worst** is the
lowest pose rate in any 2 s status interval (50/s is all of them). **Round trip** is the
heartbeat's, sampled on each status line. `host/experiments/congestion_paired.py`.

| Load on channel 1 | Delivered | Worst | Round trip, median / max |
|---|---|---|---|
| none | 99.7-99.8% | 49/s | 1.1 / 4-7 ms |
| 1 Mbps, ~25% of the air | 99.2-99.7% | 47/s | 1.1-1.5 / 6 ms |
| 1 Mbps, ~50% | 98.4-99.1% | 47/s | 2.4-2.9 / 7-15 ms |
| 1 Mbps, ~75% | 94.4-95.3% | 44/s | 4.2-4.5 / 17-20 ms |
| 1 Mbps, saturated | **17.4-17.6%** | **4-5.5/s** | **203-250 / 894-1,256 ms** |
| 6 Mbps, ~50% | 96.8% | 46/s | 1.3 / 7-9 ms |
| 6 Mbps, saturated | **29%** | **10.5-11/s** | 6.5-9.5 / 36-39 ms |

The same saturating load on a neighbouring channel (one run each):

| Load channel | 1 Mbps load: delivered, round trip median | 6 Mbps load: delivered, round trip median |
|---|---|---|
| 2 | 24%, 158 ms | 60%, 2.8 ms |
| 3 | 41%, 34 ms | 57%, 2.7 ms |
| 4 | 99.3%, 17 ms | 65%, 2.4 ms |
| 6 | 96.7%, 1.1 ms | 98.9%, 1.5 ms |

- **The pair never lost its pairing,** even at 17% delivered.
- **Neighbouring channels count:** up to 3 channels away (1 Mbps load) or 4 (6 Mbps), it is
  about as bad as the same channel. A partly overlapping channel is heard as noise, so neither
  side waits for the other.

### The real paired link, seen by a monitor Hub (same day, later)

A fourth board, a bare XIAO ESP32-C3 on master as a monitor Hub in group 5, captured the
leader's poses as they went by, timestamped at the PC. Same boards and loads, one run per row.
**Hub missed** counts missing sequence numbers and **gaps** are between poses as the Hub heard
them; the Hub's own losses are included, so they bound the follower's from above.

| Load | Delivered | Round trip, median / max | Hub missed | Gap p99 / max | Gaps > 50 / > 100 ms |
|---|---|---|---|---|---|
| none | 99.7% | 1.1 / 7-11 ms | 9 of 3,000 | 22-24 / 40 ms | 0 / 0 |
| 1 Mbps, ~25% | 99.9% | 1.1 / 15 ms | 9 | 24 / 41 ms | 0 / 0 |
| 1 Mbps, ~50% | 98.7% | 2.4 / 10 ms | 48 | 40 / 80 ms | 6 / 0 |
| 1 Mbps, ~75% | 99.1% | 3.2 / 14 ms | 30 | 28 / 84 ms | 2 / 0 |
| 1 Mbps, saturated | **14.8%** | **416 / 1,377 ms** | 2,543 | 647 / 953 ms | 263 / 196 |
| 6 Mbps, ~50% | 99.2% | 1.4 / 4 ms | 21 | 23 / 41 ms | 0 / 0 |
| 6 Mbps, saturated | **29.5%** | 8.9 / 24 ms | 2,110 | 280 / 479 ms | 439 / 187 |
| 1 Mbps, saturated, channel 3 | 61% | 31 / 172 ms | 1,762 | 187 / 377 ms | 444 / 137 |
| 6 Mbps, saturated, channel 3 | 35% | 4.6 / 21 ms | 2,000 | 221 / 380 ms | 437 / 170 |

- **Up to three quarters of the air, no gap reached 100 ms** and the worst was 84 ms: within
  what 50 Hz teleop tolerates. Saturated, gaps of 0.4-1 s are common.
- **The 0.3% lost with no load** is broadcast's floor on this channel: single poses at random
  times (no bursts, nothing periodic), the monitor Hub losing as many, no queue drops or
  skipped sends. Channel 1 is shared with three neighbouring networks; the probe's broadcasts
  lost 0.2-0.5% there with no load, unicast none (retried), and on an empty 5 GHz channel
  (149) broadcast lost none. One lost pose means a 40 ms update instead of 20 ms.
- **Run to run spread:** 75% gave 99.1% here against 94-95% earlier, and channel 3 gave 61% /
  35% against 41% / 57%. Rows near the edge need several runs to pin down.
- **The follower's receive queue overflowed under the 6 Mbps flood:** the receive callback
  queued every ESP-NOW packet it heard, whatever its group or sender, in a 24-deep queue
  (`firmware/src/mesh/paired_mesh.cpp`, `kRxQueueDepth`), and the interferer's 2,500
  broadcasts/s filled it (604 drops in 60 s). The callback now drops other groups' and unknown
  packets before queueing them, as the Hub's already did. Rerun with the fix (leader and
  follower on it, two runs): 0 queue drops, but delivery unchanged at 28-30%, so the drops had
  been almost all the interferer's packets and the lost poses were lost on the air. Ordinary
  WiFi traffic never reaches the callback; the fix matters for other ESP-NOW senders, such as
  other Cereb pairs, sharing the channel.

### The radio probe link: unicast vs broadcast

Both link boards ran the probe, with paired mode's traffic: 50 packets/s of 40 B each way, and
the Hub side pinging the node 50 times a second.
- **Unicast** (acknowledged and retried, as wireless mode's Hub-node traffic);
- **broadcast** (no ACK and no retry, as paired mode's poses and feedback).

**Delivered** is Hub to node / node to Hub. Round trip is the pings' (always unicast). 6 Mbps
unless noted, 30 s per row. `host/experiments/congestion_probe.py`.

| Load | Unicast: delivered | Unicast: round trip p50 / p99 | Broadcast: delivered | Broadcast: round trip p50 / p99 |
|---|---|---|---|---|
| none, channel 1 | 100 / 100% | 0.85 / 8 ms | 99.6 / 99.7% | 0.86 / 7-8 ms |
| 1 Mbps, ~25% | 100 / 100% | 0.85 / 9-11 ms | 99.7 / 99.7% | 0.87 / 8-12 ms |
| 1 Mbps, ~50% | 100 / 100% | 0.87 / 10-15 ms | 99.0-99.3 / 99.9% | 0.86 / 10-14 ms |
| 1 Mbps, ~75% | 100 / 100% | 4.8 / 21-27 ms | 95.4-99.1 / 98.9-99.8% | 3.0 / 12-18 ms |
| 1 Mbps, saturated | 21-24 / 17% | **3.9-4.3 s** / 5.6-6.5 s | 11 / 33-45% | 2.1-2.4 s / 3.7-4.4 s |
| 6 Mbps, ~50% | 100 / 100% | 1.2-1.3 / 9-12 ms | 97.3-99.7 / 99.7-99.8% | 1.1-1.6 / 8 ms |
| 6 Mbps, saturated | 100 / 100% | 11 / 44 ms | **44-45** / 96-97% | 8 / 34-37 ms |
| 12 Mbps link, 1 Mbps ~75% | 100 / 100% | 3.0 / 23-26 ms | 95-99 / 98.5-99.4% | 2.6-3.0 / 13-25 ms |
| 12 Mbps link, 6 Mbps saturated | 100 / 100% | 11-12 / 45-57 ms | 45-46 / 93-94% | 8.3-8.9 / 39-50 ms |
| 24 Mbps link, 1 Mbps ~75% | 100 / 100% | 2.8-3.0 / 18-23 ms | 94-99 / 96.5-99.6% | 2.4-2.9 / 12-22 ms |
| 24 Mbps link, 6 Mbps saturated | 100 / 100% | 12 / 51-57 ms | 45 / 46-51% | 8.0 / 40-48 ms |
| house WiFi on channel 10, link on 10 | 100 / 100% | 0.9-2.7 / 10-18 ms | 84-99 / 93-99.8% | 0.9-2.3 / 9-21 ms |
| same, link on 8 (overlapping) | 100 / 100% | 1.2-2.7 / 33-53 ms | **73-87** / 98-99% | 1.5-2.8 / 28-44 ms |
| same, link on 7 | 100 / 100% | 1.8-2.0 / 19-26 ms | 94-97 / 99.2-99.9% | 1.4-1.6 / 11-34 ms |

- **Unicast doesn't lose packets until the channel is saturated:** retries hide the
  collisions, and congestion shows up as latency instead (p99 21-27 ms at 75%, 44-57 ms with a
  saturating 6 Mbps load).
- **Broadcast loses what collides:**
  - about 1% at half load, up to 5% at 75%;
  - 55% one way with a saturating 6 Mbps load, while unicast still delivered everything;
  - 13-27% on a channel overlapping a busy WiFi network.
- **A saturating 1 Mbps (802.11b) load stops both:** queues fill, round trips reach seconds,
  and 75-90% of packets are lost.
- **12 or 24 Mbps doesn't help under load.** Shorter packets lower the 75%-load latency a
  little, but delivery under saturation is the same or worse, with less range.
- **Probe artefact, fixed before these runs:** with both boards starting their 50/s streams at
  the same moment, broadcast lost 2-5% on a quiet channel and ~25% at light load, in gaps of
  exact multiples of 20 ms (the two streams collided on every packet while in step). The probe's
  node now streams half a period behind the Hub. The real paired link (99.7% quiet) didn't show
  it, but a leader and follower whose 50 Hz cycles line up could.

### 5 GHz

Both C5s, 6 Mbps, the PC's own WiFi as the load, 30 s per row.

| Link channel | Load | Unicast: delivered, p50 / p99 | Broadcast: delivered, p50 / p99 |
|---|---|---|---|
| 36, 44 (inside the AP's 80 MHz) | none | 100%, 0.65 / 1-1.7 ms | 99.8-100%, 0.65 / 1-1.4 ms |
| 36, 44 | ~1,100 pings/s of 8 kB | 100%, 1.0-1.1 / 2.1-2.5 ms | 98-99%, 1.0 / 1.9-2.4 ms |
| 36, 44 | ~1,700 pings/s of 8 kB | 100%, 1.3-1.5 / 3.0-3.2 ms | 95-98.5%, 1.0-1.3 / 2.8-3.1 ms |
| 149 (outside it) | either load | 100%, 0.65 / 1.0-1.2 ms | 99.9-100%, 0.65 / 1.0-1.2 ms |

- **5 GHz holds up much better than 2.4 GHz under real traffic:** p99 stays near 3 ms. Its
  quiet-channel p99 (about 1 ms) is also far below 2.4 GHz's (about 8 ms, with 24 neighbouring
  networks).

### Takeaways

- **Paired mode** is fine up to about half the air in use (98-99% of poses, a few ms) and
  degrades to about 95% at three quarters. It collapses when the channel is saturated, or when
  a busy network sits 1-3 channels away. Its broadcasts are never retried, which is what makes
  it lose more than unicast under load. A monitor Hub saw no gap over 100 ms up to three
  quarters of the air.
- **Channel choice matters more than rate:** a channel 5 or more away from busy networks, or
  5 GHz, removes most of the effect. Auto picks the quietest channel at boot, but traffic that
  starts later isn't seen.
- **Not tested:**
  - range (sensitivity) under load;
  - a real moving arm;
  - the follower's feedback stream (its arm didn't answer, in either Part B run);
  - wireless mode through a Hub end to end;
  - a loaded channel versus a different AP make (only the ESP32 interferer and one house AP).

## C3 regression check, firmware 0.4.0 (2026-10-15)

*(Moved from docs/boards.md, §6.7, on 2026-12-01.)*

XIAO boards: OTA from 0.3.0 on all three;
paired mode 0 missed packets in 2 minutes, follower within 0.55; wireless 12,000 read-only
sync_reads, 0 failed, 39 retried (0.32%; leader before: 0.45%), p50 7.1ms; wired 12,000
sync_reads, 3 failed -- the same 3 with the previous firmware on the same leader node, so its
wiring, not this change. Native packet tests, `compare_paired.py`, `compare_dxl_packets.py` and
`compare_leap_crawl.py` (since removed) pass. The SuperMini and HAT images build; neither has run on hardware
in this check.

## USB WiFi (dongle and hotspot) results, 2026-10-30

Moved from docs/guides/usb-wifi.md on 2026-12-01.

**Tested (2026-10-30), XIAO ESP32-C5 Hub (and a XIAO ESP32-C3 Hub, last rows), Ubuntu PC:**

| Test | Result |
|---|---|
| Dongle, 2.4 GHz (house WiFi, channel 10) | Router 3 ms, internet ping 12 ms |
| Dongle, 5 GHz (channel 44) | Router 3.5 ms, internet ping 12 ms, download 6.4 Mbit/s, upload 4.9 Mbit/s |
| Hotspot, 2.4 GHz, phone as client, PC sharing its internet | Phone: download 3.8 Mbit/s, upload 4.3 Mbit/s |
| Hotspot, 5 GHz (channel 36), phone, PC sharing its internet | Phone: download 4.5 Mbit/s, upload 5.4 Mbit/s; PC to phone ping 4-53 ms |
| USB link alone, 1,400-byte pings both ways | 4.2 Mbit/s each way at once, 0 lost; 0.8 ms round trip |
| **XIAO ESP32-C3 Hub:** USB link alone | 4.4 Mbit/s each way at once, 0 lost; 1.0 ms round trip |
| C3, hotspot (2.4 GHz, channel 6), phone, PC sharing its internet | Phone: download 4.3 Mbit/s, upload 4.3 Mbit/s |
| C3, dongle (house WiFi, channel 10) | Router 4.5 ms, internet ping 13.5 ms, download 6.9 Mbit/s, upload 5.5 Mbit/s |

**Tested (2026-10-30), the same Hub, MacBook Pro (macOS), online over its own WiFi:**

| Test | Result |
|---|---|
| Hotspot, 5 GHz (channel 36), phone, Mac sharing its internet | Phone: download 3.9 Mbit/s, upload 5.3 Mbit/s. `utun6` at 10.77.0.2; Mac to Hub ping 7 ms, to phone 8-15 ms (50 of 50 at 0.1 s, 23 ms average); 1,400-byte pings pass, 1,401 with DF refused |
| Hotspot cleanup on Ctrl-C | pf anchor empty, `net.inet.ip.forwarding` back to 0, route and `utun6` gone |
| Dongle, 5 GHz (channel 44), the Mac on the same house WiFi itself | Through `utun6` (`ping -b`, `curl --interface`): router 3.5-4.5 ms, 1.1.1.1 12.8 ms, download 6.7 Mbit/s, upload 5.3 Mbit/s |
| Dongle with `--default-route` | Internet through `utun6`, the LAN stays on `en0`: 1.1.1.1 12.6 ms, download 6.7 Mbit/s, upload 5.3 Mbit/s; the Mac's own internet traffic ran over it during the test |

- **macOS dongle route fix (2026-10-30):** the first version added a plain route (not scoped to
  `utunN`) when the Mac was already on the dongle's network. `route delete` then took `en0`'s own
  LAN route with it. If a Mac is left like that (no `192.168.1 ... en0` line in `netstat -rn`),
  turning its Wi-Fi off and on restores it.

## Paired mode, still and moving (2027-01-01, firmware 0.9.0)

Leader: carrier v2 with a XIAO ESP32-C3; follower: carrier v2 with a XIAO ESP32-C5; both SO-101
arms calibrated with lerobot. 2.4 GHz channel 1, the leader's Auto pick (its scan saw 15
networks nearby). Nothing written to a servo from the PC; the follower copied the leader as
usual.

- **Two ways of counting:**
  - **Board counters:** both nodes' `[status]` lines on USB, timestamped on the PC; "poses
    sent" and "poses received" interpolated to the same PC times before comparing (without that,
    the two boards' 2 s status intervals skew a 5-minute count by up to ±0.7%);
  - **Monitor Hub** (XIAO ESP32-C5, monitor mode, group 0, next to the follower):
    `host/experiments/bench_latency.py paired`, as on 2026-10-28. Delivery from the pose
    sequence numbers it hears; gaps from its arrival times at the PC. It counts what reaches the
    Hub, not what the follower received.
- **Moving:** the leader moved by hand for two 2-minute stretches, 20 s apart, with big moves and
  the gripper opening and closing.

| Run | Poses delivered | Feedback delivered | Longest pose gap (p99) | Round trip median (p99, max) | Pose to servo write, avg (max) |
|---|---|---|---|---|---|
| Still, counters, 3 × 5 min (a Hub in dongle mode nearby, below) | 99.63 / 99.78 / 99.74% | 99.64 / 99.92 / 99.90% | | 1.14 ms (9-12, 14.9) | 0.38 ms (4.7) |
| Moving, person between the arms, counters (dongle Hub) | 98.44 / 98.84% | 97.27 / 98.75% | | 1.0-1.1 ms (9-10, 10.7) | 0.38-0.92 ms (2.1) |
| **Still, nobody near, monitor Hub, 5 min** | **99.93%** (10 missed of 14,986) | 99.92% | 52 ms (22.9) | 1.06-1.17 ms (5.5-5.7, 11.4) | **0.37 ms (0.67)** |
| Moving, person between the arms, monitor Hub | 98.89 / 99.82% | 98.66 / 99.19% | 60 ms (23-40) | 1.1 ms (6-13, 27.6) | 0.43 ms (2.0), whole run |
| **Moving, person to the side, monitor Hub** | **99.81 / 99.88%** | 99.95 / 99.86% | 60 ms (22-23) | 1.15 ms (5-11, 13.0) | **0.37 ms (1.5)**, whole run |

- **A person between the boards costs about 1% of poses,** moving or not: the 20 s rest between
  the two moving stretches lost as much (98.86%) as the moving ones. Moving the leader from the
  side cost almost nothing. The longest gap stayed at 60-74 ms (three or four poses).
- **The follower's timing doesn't change with motion:** 0.37 ms average from a pose's arrival to
  the servo write, still or moving. (One early moving stretch, the first after the leader's arm
  had been off, rose to 1.4 ms average and fell back over 90 s; it didn't repeat.)
- **A Hub left in dongle mode** scanning for a WiFi network that isn't in range was powered
  during the counter runs. Its effect wasn't separated from the person's: the moving losses came
  back with the Hub silent.
- **Leader movement to the follower's goal,** estimated from these parts (not measured end to
  end): about 12 ms average, most of it the wait for the leader's next 20 ms read.
- **Opening a C3/C5 port on macOS resets the board** even with DTR/RTS cleared, as does closing
  it: keep both ports open for a whole run, and expect the follower to soft-start to the
  leader's pose when it's opened.
