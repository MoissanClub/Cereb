# Latency in crowded rooms: analysis and improvement plan

Status: analysis and plan from 2026-10-18. **Implemented on master:** simulated congestion
(layer 1) and items 1-2 ("Step 1 results" below). Broadcast streams (read subscriptions,
broadcast goal writes) were released in 0.6.0 ([broadcast-streams.md](../broadcast-streams.md)).

## What happened

A presentation with a live demo, about 30 people in a full room. Two demos, both through a Hub
in bridge mode and `cereb-wireless-bridge`, on radio channel 1 (Hub channel setting Auto):

1. **LeKiwi with an SO-101 leader arm**: `examples/lekiwi/web_server/leader_keyboard_client.py`
   (lerobot repo) reads the leader through `/tmp/cereb/leader-9198` and sends positions to the
   LeKiwi's web server over WiFi (WebSocket).
2. **LEAP Hand gesture mimic**: `hand_demo.py` (LEAP_Hand_API repo), realtime mode, driving the
   hand through `/tmp/cereb/leader-65E0`.

Both showed obvious, growing lag.

## Evidence (bridge summaries from the demos)

### SO-101 leader (node 1), ~37 minutes

| | demo room | bench, channel 1 (2026-10-17) |
|---|---|---|
| relays | 68,413+ | -- |
| reads retried by the bridge | ~8% early, ~5% overall | ~0.4% |
| failed reads (no reply in 3 tries) | 272+ (~4 per 1,000) | ~1 per 10,000 |
| lost (no reply even after 2 s) | 216 | single digits per 30 min |

Every request was the same 6-servo position read (`ff ff fe 0a 82 38 02 01 02 03 04 05 06 26`).

### LEAP Hand (node 0), ~2-3 minutes

| | count |
|---|---|
| relays | 8,263 |
| unconfirmed no-reply writes (16-servo goal sync_write, ~100/s) | **5,579** |
| lost | 797 |
| failed reads (16-servo position sync read) | 129 |
| stale replies dropped | 110 |

At the end the relay count stops growing while summaries keep printing: the script had stalled,
right after unicast writes to address 64 (Torque_Enable) of servos 0 and 1 failed.

## Analysis

### 1. The room made every radio exchange slow

On the bench a relay round trip is 2-3 ms (node <-> Hub, 1 Mbps ESP-NOW; 6 Mbps since
2026-10-29). In the room, most
write acknowledgements didn't arrive within 15 ms, and reads were retried 10-20x more often.
That fits 2.4 GHz congestion: phones and laptops in a full room, each ESP-NOW frame waiting for
airtime (CSMA backoff) and being resent by the MAC. ESP-NOW has no priority over that traffic.

Auto picked channel 1 because it has the fewest visible access points. A room full of clients
(phones, laptops) is traffic the access-point scan doesn't count.

### 2. The bridge turned slow acknowledgements into a growing backlog (LEAP Hand)

`cereb-wireless-bridge` handles one request at a time per node. For a write that gets no servo
reply (the goal-position `sync_write`), it still waits up to `--timeout` (15 ms) for the node's
acknowledgement frame before reading the next request from the PTY.

- In the room nearly every acknowledgement took longer than 15 ms, so every write cost 15 ms.
- 15 ms per write caps the bridge at ~66 writes/s; the hand script sends ~100/s.
- The surplus queues in the PTY. Commands reach the hand later and later for as long as the
  congestion lasts -- lag that grows, not just a fixed delay.

The 15 ms wait buys nothing: the SDK expects no reply to a broadcast write, and a lost write is
superseded by the next one 10 ms later.

### 3. The node holds only one pending request

`HubClient` keeps a single pending raw-relay request (`pending_relay_`). A request that arrives
while the previous one is still waiting overwrites it. Today the bridge's one-at-a-time sending
hides this; any change that stops waiting on writes (point 2) would expose it -- e.g. a read
overwritten by the next write, so the read times out.

### 4. The clients turn each failed read into a long pause

- `leader_keyboard_client.py`: `leader.get_action()` raises `ConnectionError` on a failed read.
  `ConnectionError` is an `OSError`, so the WebSocket reconnect handler catches it:
  reconnects the WebSocket and sleeps **1 s**. ~270 failed reads -> a 1 s freeze every few
  seconds during the bad stretches. This is probably the main cause of the SO-101 lag.
- `hand_demo.py`: read failures are retried now (`ReadTimeout`, 2026-10-16), but a failed
  **write** still goes to the generic handler: port reconnect plus a **0.5 s** pause. The final
  stall in the LEAP log follows failed Torque_Enable writes.
- lerobot's `sync_read` gives up after one try by default, so any read failure surfaces.

### 5. The LeKiwi link is a second radio link

The leader positions go laptop -> Pi over WiFi (WebSocket to the web server), separate from
Cereb. If that was 2.4 GHz in the same room it added its own delay, which the bridge log can't
show. Not measured.

## Improvement plan

Ordered by expected effect on the demos. Owner: **C** = Cereb, **U** = user's repos (lerobot,
LEAP_Hand_API), changed only with explicit approval.

| # | Change | Owner | Addresses |
|---|---|---|---|
| 1 | Bridge: don't wait for the acknowledgement of a no-reply write -- send it and take the next request. Optionally coalesce: when several goal writes are queued for a node, send only the newest. | C | 2 |
| 2 | Node: a small request queue (e.g. 4) instead of one slot, processed in order. | C | 3 |
| 3 | Bridge: latency in the summary line -- per node median / p99 / max round trip, acknowledgement delay for writes, queue depth. Shows congestion live. | C | diagnosis |
| 4 | Bridge test option to delay acknowledgements (and/or drop a fraction), to reproduce the backlog on the bench and show 1-2 fix it. | C | testing |
| 5 | `leader_keyboard_client.py`: catch the leader's failed read on its own (skip the frame), not as a WebSocket loss. | U | 4 |
| 6 | `hand_demo.py`: a failed write skips the cycle instead of reconnecting and pausing. | U | 4 |
| 7 | Auto channel by measured airtime: listen on each channel (promiscuous) for a moment and count frames/bytes, not just visible access points; optionally re-pick before a demo. | C | 1 |
| 8 | Demo practice: the leader arm (next to the laptop) in **wired** mode -- no radio at all; the LeKiwi laptop <-> Pi link on 5 GHz where possible. | ops | 1, 5 |
| 9 | Hardware: ESP32-C5 boards (e.g. XIAO ESP32-C5) support ESP-NOW on **5 GHz**, far less crowded. Roadmap item. | C | 1 |

### Additions after discussion (2026-10-18)

- **Radio send timing (diagnosis, with item 3).** On the Hub and every node, time each
  `esp_now_send()` from the call to its send callback, and count failed sends; report
  median / p99 / max in the status line. That measures directly how long frames spend in MAC
  retries and channel backoff -- quiet bench vs loaded channel.
- **Never queue stale data (requirement for item 1).** Sending writes without waiting moves
  the queue from the bridge into the radio's TX queue, where a frame stuck in MAC retries
  delays everything behind it (bufferbloat). Wherever requests can queue -- bridge, Hub, node --
  keep only the newest goal per node.
- **"Latest only" streaming.** Don't hand the radio a new pose while the previous one is still
  in flight; when its send callback fires, send the newest pose, skipping stale ones. Applies
  to paired mode's 50 Hz pose stream today, and to goal writes after item 1.
- **Broadcast for streaming poses (option).** Broadcast frames get no MAC ACK and no retries: a
  collision costs one frame, replaced by the next pose 20 ms later -- better for a position
  stream than reliable-but-late delivery. Requests and replies stay unicast.
- **6 Mbps under contention.** The 1 Mbps vs 6 Mbps bench test (2026-10-17) was against bursty
  outside interference, where shorter frames help little. With many stations contending,
  shorter airtime (~0.6 ms -> ~0.1 ms for a small pose frame, ~2.5 ms -> ~0.4 ms for a
  250-byte relay frame) should mean fewer collisions. Re-test with simulated congestion.
- **Channel choice by measurement (item 7).** Busy channels differ by venue (on our bench
  channel 6 was far worse than 1); measure the room's traffic rather than assume.

## Simulating congestion

The room can't be recreated, so build congestion that can be dialed up and repeated, and check
it against what the room did to us before trusting it.

**Target: reproduce the demo numbers** with the current software (bridge summary):

| metric | quiet bench | demo room |
|---|---|---|
| SO-101 reads retried | ~0.4% | 5-8% |
| SO-101 failed reads | ~1 per 10,000 | ~4 per 1,000 |
| LEAP goal writes unconfirmed (>15 ms) | ~0% | ~70% |
| relay round trip | 2-3 ms | often >15 ms |

A setup counts as "congested like the room" when the current software shows numbers in that
range; improvements are then compared at the same setting.

### Layer 1 -- simulated congestion on the Hub (no radio)

Options in the bridge (and, if needed, the Hub firmware) to add a random delay and/or drop a
fraction of relay responses and acknowledgements. Deterministic and quick: tests the bridge and
queue logic (items 1, 2, latest-only) -- e.g. the current bridge's backlog growing at 100 writes/s
with 20 ms acknowledgements, and the fixed one staying bounded. Doesn't model the radio itself.

**Built (2026-10-18).** In the Hub firmware (`mesh/link_impairment.*`), on relay traffic only
(PC -> node requests, node -> PC replies; registration, heartbeats and announces untouched so
nodes stay registered). Each direction is a FIFO "air": a frame waits for the one before it,
then takes `service + 0..jitter` ms plus MAC-style retries (each with `retry` %, backoff
doubling from the first value), and `loss` % are dropped; a 32-frame queue refuses more
(overflow). Set from the PC through the bridge -- RAM only, off at every bridge start:

```
cereb-wireless-bridge --hub-port 47B0 --impair "service=1 jitter=2 retry=12x5@2 loss=0.2"
# while running: type `impair <spec>` / `impair off` / `impair` / `stats` in the bridge's terminal,
# or:  echo "impair service=3 jitter=5 retry=20x4@2" > /tmp/cereb/control
```

The Hub's status line (`--hub-log`) then shows per direction: frames, deepest queue, longest
added delay, lost, overflow.

**Calibration (leader SO-101 node, read-only and no-op writes -- nothing moved):**

| setting | 6-servo reads: retried / failed | 100 Hz no-op writes + reads |
|---|---|---|
| off | 0.4% / 0 in 1,000; p50 6.0 ms | 96-97 writes/s; reads p50 11 ms, 0 failed |
| `service=3 jitter=3` | 70% / 1 in 1,000 | -- |
| **SO-101 room** `service=1 jitter=2 retry=12x5@2 loss=0.2` | **5.0-6.8%** / 1 in 3,000; p50 11 ms | 87 writes/s, 2% writes unconfirmed, reads p50 23 ms |
| `service=2 jitter=3 retry=15x4@2` | -- | 10.6% unconfirmed; backlog: every read fails |
| **LEAP room** `service=3 jitter=5 retry=20x4@2` (between the two below) | -- | **~65% unconfirmed**; backlog, every read fails |
| `service=3 jitter=4 retry=20x4@2` | -- | 51% unconfirmed; backlog |
| `service=4 jitter=5 retry=20x4@2` | -- | 81% unconfirmed; backlog |

The SO-101 preset matches the room's retry rate; its failures are lower (the room's came in
clusters). The LEAP preset reproduces the room's growing backlog: the current bridge forwards
fewer requests than the client sends (~66-80/s vs 100/s) and reads time out behind the queued
writes -- the baseline every fix gets measured against.

### Layer 2 -- ESP32 traffic generators (controlled RF load)

Spare ESP32 boards flashed with a small "traffic generator" image that sends frames on the
test channel at a set rate, size and PHY rate -- e.g. ESP-NOW broadcasts or raw 802.11 frames
(`esp_wifi_80211_tx`), which go through the normal carrier sense and backoff like any WiFi
station. Settings: frames per second, frame size, rate, on/off duty cycle. Two to four boards
give real contention (one radio can't collide with itself). Repeatable airtime load, cheap,
and close to what matters: other stations competing for the channel. Should not ignore carrier
sense (that would be jamming, not congestion), and runs only in short tests -- it also slows
any WiFi on that channel nearby.

### Layer 3 -- real WiFi traffic (realistic final check)

A WiFi network on the test channel carrying real traffic: an access point fixed to that channel
(a spare router, a phone hotspot, or the USB WiFi adapter in AP mode) with one or more clients
running `iperf3` (UDP at a set bandwidth, e.g. 5/20/50 Mbit/s, or TCP flat out). Real 802.11n
behavior -- rate adaptation, aggregation, many short frames -- closest to a room of laptops and
phones. Less precisely controlled than layer 2; use it to confirm what layers 1-2 showed.

### Measuring during a run

- bridge summary: retries, failures, unconfirmed writes, plus item 3's latency figures;
- Hub/node status lines: radio send timing and failed sends (additions above);
- the 30-minute read test and the LEAP write+read pattern, run at each load level.

## Step 1 results: items 1 and 2 (2026-10-19)

Built:

- **Bridge**: no-reply writes are sent without waiting and ask the node for no acknowledgement
  (`RELAY_REQ_NO_ACK` in the request's `ok` byte; older nodes ignore it). `--wait-writes`
  restores the old waiting, for comparisons.
- **Hub**: one relay frame on the air per node at a time (next one after ESP-NOW's send
  callback); a short per-node queue where a newer goal write replaces a waiting one of the same
  kind (broadcast write / sync_write, same protocol, instruction and start address --
  `motor/servo_packet_kind.h`), and reads go ahead of waiting goal writes. A queued request is
  sent at once when the node is idle.
- **Node**: a 4-entry request queue instead of one slot, with the same goal-write replacement.

Measured on two HAT nodes (SO-101 arms, reads and no-op writes to absent IDs -- nothing moved),
100 Hz writes plus a 6-servo read every 10th cycle, 20 s per run:

| setting | before (`--wait-writes`) | after |
|---|---|---|
| quiet, plain reads | p50 5.9 ms, p99 8.8 ms, 0 failed (master) | p50 5.9-6.0 ms, p99 9.3 ms, 0 failed |
| quiet, writes + reads | reads p50 10.0-10.5 ms | reads p50 7.4 ms |
| SO-101 room, one node | reads p50 20 ms, 0 failed | reads p50 15 ms, 0 failed |
| SO-101 room, **two nodes** | -- | reads p50 15-16 ms, ~1% failed |
| LEAP room, one node | **every read failed** (backlog) | ~96% of reads ok, p50 ~25 ms |
| LEAP room, two nodes | every read failed | still nearly every read fails |

At the LEAP-room setting two nodes each writing at 100 Hz need more airtime than the simulated
channel has (~5.5 ms per frame plus retries); no ordering fixes that. The remaining lever is
airtime itself -- broadcast streams (no MAC ACK, no retries), node-published positions instead
of request/response reads, fewer or smaller frames, a less busy channel.

A regression found on the way: the Hub first sent a queued request only on the next loop pass,
which added ~1.5 ms median and a ~23 ms p99 even on a quiet channel; it now sends at once.

## Step 2: read subscriptions (2026-10-19)

lerobot reads the same positions every 33 ms. Relayed, each read costs a request on the air, a
wait for the bus, a reply back, and MAC retries for both. Instead the node now **publishes**:

- `cereb-wireless-bridge` notices a read repeated at a steady rate (3 times within 1.5 s) and
  subscribes it on the node (`MSG_HUB_READ_SUBSCRIBE`, through the Hub, reliable): "repeat
  these exact bytes on your bus every N ms" -- N = the client's own interval (10-100 ms), or
  `--stream-period-ms`. Raw bytes, so Feetech and Dynamixel alike.
- The node runs it and **broadcasts** each reply (`MSG_HUB_READ_PUBLISH`): no MAC ACK, no
  retries; a lost one is replaced one period later. Sequence numbers show losses.
- The bridge keeps the newest reply and answers the client's read from it at once if it is
  younger than 4 periods, at least 100 ms (`--stream-max-age-ms`), otherwise relays the read as
  before. (2 periods at first: one burst of lost publishes then sent reads back to the slow,
  failing relay path and stopped lerobot.)
- Up to 4 subscriptions per node; renewed every second, ended after 3 s unused (the node also
  drops one it hasn't heard renewed for 3 s). Any other read is relayed, so one-off reads
  (calibration, checking a write) are always fresh. `--no-stream` turns it off.
- Simulated congestion treats published replies as broadcasts: no retries -- a frame that would
  have needed one is lost instead.

Trade-off: a served reply is up to 4 periods old (in real teleop at 60 Hz: p50 16-22 ms, p99
41-48 ms quiet; p50 17-20 ms, p99 80-92 ms under LEAP-room congestion), where a
relayed one is fresh on arrival but takes 6-35 ms to arrive and can fail.

**Both nodes at once, 30 Hz read + no-op write each (nothing moved), 20 s per setting:**

| setting | relayed (`--no-stream`) | streamed |
|---|---|---|
| quiet | read p50 6.3-7.2 ms, 0 failed | **p50 0.5 ms, p99 1-2 ms**, 0 failed |
| SO-101 room | p50 12 ms, 1-2 failed | **p50 0.5 ms**, 0 failed |
| LEAP room | **568 of 579 failed** | **1 of 598 failed**, p50 0.5 ms |

Over the run ~98% of reads were answered from the stream, ~2% were relayed because the newest
reply was too old, and ~12% of publishes were lost on the air (nearly all at the LEAP-room
setting) -- each loss only means the next read uses the reply from one period earlier.

## Step 3: broadcast goal writes (2026-10-19)

- Only **write streams** go this way: a write to the broadcast servo ID whose instruction and
  start address repeat 3 times within 1.5 s (like a read becomes a subscription) -- lerobot's
  `Goal_Position` sync_write every loop. A one-off broadcast-ID write (lerobot's `configure()`:
  torque, lock) goes unicast with radio retries and waits for the node's acknowledgement,
  resent once if none comes (first version: every broadcast-ID write went by broadcast, so a
  lost one-off torque write would have vanished silently).
- The bridge marks a goal write it sends without waiting as "broadcast OK"
  (`RELAY_REQ_BROADCAST_OK` in the request's `ok` byte; `--no-broadcast-writes` turns it off).
- The Hub sends such a write as one broadcast (`MSG_HUB_GOAL_BROADCAST`): the target node's
  MAC and a 16-bit per-node sequence number inside, no MAC ACK, no retries. One broadcast goal
  on the air at a time; a newer goal still replaces a waiting one. A goal not followed by a
  newer one within 50 ms is sent again, up to twice, so a lost final goal still arrives.
- A node takes only a broadcast from its Hub, addressed to itself, newer than the last goal it
  applied (repeats and late frames are dropped), into its request queue.
- Simulated congestion treats them as broadcasts (would-be retries become losses).
- About 1 in 100 broadcast sends never gets ESP-NOW's send callback, on a quiet channel too
  (cause not found); the Hub frees the broadcast slot after 20 ms in that case.

Two nodes, 100 Hz no-op goal writes + reads (streamed) each, LEAP-room congestion, 20 s:

| | unicast goals (`--no-broadcast-writes`) | broadcast goals |
|---|---|---|
| reads | 5 failed | 0 failed, p50 0.6-0.8 ms |
| goals the Hub dropped as stale (replaced) | 1,206 | ~510 |
| goals applied by the nodes | (not counted) | ~80% of those sent; the rest lost on the air, each replaced 10 ms later |

Quiet channel: the follower applied 596 of 598 broadcast goals and ignored both repeats.

### Testing plan (once approved)

- Bench, quiet: before/after numbers for SO-101 and LEAP Hand (relay latency, failures,
  backlog) -- no regression.
- Bench, simulated congestion (item 4): the current bridge shows the backlog growing; with 1-2
  latency stays bounded.
- Real congestion is hard to reproduce on demand; a busy room or a deliberately loaded channel
  (e.g. a laptop streaming on channel 1 near the boards) as a final check.

## Open questions for discussion

1. Coalescing goal writes (item 1): only Goal_Position sync_writes, or any repeated write to
   the same address? Coalescing changes what reaches the servos (intermediate goals are skipped).
2. Should the bridge enforce a per-node rate limit or report when the client sends faster than
   the link sustains?
3. Queue depth and policy on the node (item 2): drop oldest writes first, never drop reads?
4. Item 7: how long to listen per channel at boot (adds startup time), and whether a Hub may
   change channel while running (nodes would follow by hopping).
5. Items 5-6 touch your repos: OK to change, or would you rather do them?
6. Item 9: worth ordering ESP32-C5 boards to evaluate?
