# Broadcast streams

Designed 2026-10-19, released in 0.6.0. Why and how measurements are in
[history/latency-improvement.md](history/latency-improvement.md) (steps 2-3) and
[history/measurements.md](history/measurements.md).

## Why

A unicast ESP-NOW frame is acknowledged by the receiving radio and retried by the sending radio
when no acknowledgement comes back. On a congested channel a frame can be retried many times,
and everything behind it waits: a stream of positions arrives late, and old positions are
worthless. A **broadcast** frame (to `FF:FF:FF:FF:FF:FF`) is sent once -- no acknowledgement, no
retries. For data that is repeated every few milliseconds, a lost frame costs one period: the
next one replaces it.

So repeated streams go by broadcast, newest wins; anything sent once goes unicast and reliably.

## What travels how

### Wireless mode (PC <-> `cereb-wireless-bridge` <-> Hub <-> node)

| traffic | direction | transport |
|---|---|---|
| read subscription (`MSG_HUB_READ_SUBSCRIBE`) and its renewal every 1 s | PC -> Hub -> node | unicast, radio retries |
| **streamed read replies** (`MSG_HUB_READ_PUBLISH`) | node -> Hub -> PC | **broadcast** |
| one-off read and its reply (`MSG_HUB_RAW_RELAY`) | both ways | unicast; the bridge also retries |
| **stream goal writes** (`MSG_HUB_GOAL_BROADCAST`) | PC -> Hub -> node | **broadcast**, no acknowledgement |
| one-off write and the node's acknowledgement (`MSG_HUB_RAW_RELAY`) | both ways | unicast; the bridge waits for the acknowledgement, resends once |
| write to one servo ID (the servo replies) | both ways | unicast |
| registration, heartbeats | both ways | unicast |
| Hub announce | Hub -> all | broadcast |

### Paired mode (node <-> node, no Hub)

| traffic | direction | transport |
|---|---|---|
| **poses** (`MSG_PAIRED_POSE`, 50 Hz) | leader -> follower | **broadcast** |
| **feedback** (`MSG_PAIRED_FEEDBACK`, 50 Hz) | follower -> leader | **broadcast** |
| pairing, heartbeats, torque-limit commands | both ways | unicast |

A receiver takes poses and feedback only from its paired peer's MAC address (a broadcast still
carries the sender's address), so a peer on older firmware works either way.

## Stream or one-off: who decides

The **bridge** decides, from repetition -- the Hub and nodes only follow its marks.

- **Reads**: the same read bytes 3 times within 1.5 s become a subscription. The node repeats
  that raw read on its bus every period and broadcasts each reply; the bridge answers the
  client's read at once from the newest reply if it is younger than 4 periods (at least
  100 ms), otherwise relays the read. The period follows the client's own rate (re-measured
  every second, 10-100 ms). Up to 4 subscriptions per node; one ends after 3 s unused.
- **Writes** to the broadcast servo ID (a broadcast write or `sync_write`): the same instruction
  and start address 3 times within 1.5 s make a write stream (ended after 3 s unused). Stream
  writes are sent without waiting, marked "no acknowledgement" and "broadcast OK"
  (`RELAY_REQ_NO_ACK`, `RELAY_REQ_BROADCAST_OK` in the request's `ok` byte). Every other write
  waits for the node's acknowledgement.

lerobot teleoperation, per loop: the follower gets one `sync_write` of `Goal_Position` (a write
stream) and three `sync_read`s -- `Present_Position`, `Present_Load`, `Present_Velocity` (three
subscriptions); the leader one `sync_read` of `Present_Position` (one subscription). Its
startup `configure()` sends two one-off broadcast-ID writes (sent reliably) and single-servo
writes (always reliable).

## Never queue stale data

- **Hub**: one relay frame on the air per node, and one broadcast goal on the air at a time;
  a newer goal write replaces a waiting one of the same kind, and reads go ahead of waiting goal
  writes. If no newer goal follows within 50 ms, the last one is sent again (up to twice) so a
  lost final goal still arrives.
- **Node**: a 4-entry request queue with the same replacement; applies a broadcast goal only if
  it is newer than the last one applied (16-bit sequence).
- **Paired mode**: a tick whose previous pose (or feedback) frame is still going out skips its
  frame; the follower drops a pose older than one it has (32-bit sequence, reset on pairing).
- About 1 in 100 broadcast sends never gets ESP-NOW's send callback (quiet channel too, cause
  unknown): broadcast slots are freed after 20 ms regardless.

## Trade-offs

- Data served from a stream is slightly old: in real teleop at 60 Hz, p50 8 ms / p99 24-29 ms on
  a quiet channel, p50 11-12 / p99 56-58 ms under simulated heavy congestion -- instead of a
  relayed read that is fresh on arrival but takes 6-35 ms and can fail.
- More frames are lost (no retries): paired mode on a quiet channel missed ~0.08% of poses at
  the monitor (unicast: ~0.003%), each replaced 20 ms later.
- One-off reads can't be streamed. lerobot reads each joint's calibration once at connect with
  a single try, so connecting while the channel is already badly congested can fail (restart
  it).

## Options and compatibility

`cereb-wireless-bridge`: `--no-stream` (relay every read), `--stream-period-ms`,
`--stream-max-age-ms`, `--no-broadcast-writes` (stream writes unicast), `--wait-writes` (wait
for every write's acknowledgement, the pre-2026-10-18 behavior). Its summary line shows streamed
reads (served, too old, published, lost on air, served age) and writes (streams vs one-off).

New messages (`MSG_HUB_READ_SUBSCRIBE` 0x36, `MSG_HUB_READ_PUBLISH` 0x37,
`MSG_HUB_GOAL_BROADCAST` 0x38); protocol version unchanged (4). **Update every board together**:
with an older node, subscriptions just fall back to relayed reads, but broadcast goals are ignored
(its arm wouldn't move) -- use `--no-broadcast-writes` until it is updated.

## Not tested yet

- A real crowded room; paired mode under congestion (no Hub in its path, so the Hub's simulated
  congestion can't reach it -- needs real traffic, "Layer 2" in history/latency-improvement.md).
- The LEAP Hand (its 16-servo read reply, 240 bytes, fits one published frame by design).
