# Wireless CAN (CAN Phase 2): design

Status (2026-10-30): done. Passes with no arm (section "First results") and with a real AgileX
PiPER over 2.4 GHz: piper_sdk reads and a slow joint move ([roadmap](roadmap.md), "Testing on
the PiPER"). How to use it: [guides/can.md](guides/can.md).
PC side decided: the bridge's slcan PTY (section 1), for several CAN nodes on one Hub.

Code:
- **Node:** `firmware/src/mesh/wireless_can.cpp`;
- **Batch format:** `firmware/src/transport/can_batch.h` and `host/cereb/hub_serial.py`;
- **Hub:** forwards both message types in `firmware/src/mesh/hub_mode.cpp`;
- **PC bridge's slcan PTY:** `host/cereb/wireless_can.py`;
- **Tests:**
  - no hardware: `firmware/test/native/test_can_batch.cpp`, `host/tests/unit/test_wireless_can.py`;
  - on the boards: `host/tests/hardware/test_wireless_can.py`. Phase 1 (wired CAN over slcan) and the radio
probe that sized this are in [roadmap.md](roadmap.md) and
[history/measurements.md](history/measurements.md) ("Radio probe").

**Goal:** a CAN arm on a wireless node, driven from the PC exactly as in wired mode: the PC sees
a SocketCAN interface (`can_left`), and `piper_sdk` / `openarm_can` and the programs built on
them run unchanged.

## What the numbers say

- **Traffic, PiPER:** ~1,000 command frames/s to the arm (5 per 200 Hz cycle) and ~3,040
  feedback frames/s from it, all standard IDs with 8 data bytes: ~111-135 bits each on the bus,
  about half of 1 Mbit/s.
- **Radio at 6 Mbps** (the default on both bands since 2026-10-29), two C5s at 30 cm:
  - ~1,550 250-byte packets/s one way, each room for ~20 CAN frames;
  - PiPER's traffic as one packet per 5 ms cycle each way: 100% delivered, ping round trip
    1.0 ms median, 2.1 ms (5 GHz) / 6.1 ms (2.4 GHz) p99;
  - the same frames in 1 ms batches (5x the packets): 2-5x the p99. **Fewer, larger packets.**
  - a band or channel change: about 1 s of losses and 0.5 s round trips.
- **Host side:** python-can's `slcan` reads a byte per system call and can't take 3,000
  frames/s; the kernel's slcan (`slcand`) does (30 min soak, 0 lost).

## The design

```
 PC                                 Hub (USB)              node (CAN on J6)        arm
 piper_sdk -> can_left (SocketCAN)
   slcand -> PTY /tmp/cereb/can-XXXX
     cereb-wireless-bridge  <-- framed USB -->  Hub  <-- ESP-NOW -->  node  <-- CAN -->  arm
       slcan text <-> CAN batches              forwards              batches, TWAI
```

### 1. The PC side: the bridge offers slcan on a PTY

The roadmap's sketch had the Hub itself speak slcan on its USB port. Instead, the existing
`cereb-wireless-bridge` gives each registered CAN node a PTY that speaks slcan, the way it
already gives each servo node a PTY that speaks Feetech/Dynamixel:

- `sudo tools/slcan_up.sh /tmp/cereb/can-BBA8 can_left` attaches it; the kernel's slcan does the
  parsing, so the 3,000 frames/s path never goes through python-can.
- **Why the bridge, not the Hub:**
  - the Hub's USB port already carries framed traffic for several nodes plus log text; raw
    slcan there would mean a separate "CAN Hub" mode, one node only;
  - several CAN nodes per Hub come for free (one PTY, one `canN` each), and servo and CAN
    nodes can share a Hub;
  - slcan parsing and formatting move to the PC: the Hub stays a forwarder of opaque packets,
    as it is for servo traffic.
- **Measured** (`host/experiments/bridge_latency.py`, history/measurements.md "Bridge
  latency"): the bridge adds about 0.3-0.4 ms median and p99 at PiPER's rate, ~10% of a core,
  nothing lost; a bridge thread computing 90% of the time takes the p99 to ~3 ms.
- **The cost:** a bridge process must run, as for wireless servo nodes today; Linux only for
  SocketCAN (macOS/Windows could open the PTY's slcan in python-can, at lower rates).
- The bridge handles the slcan commands itself (`O`/`L`/`C`, `S3`-`S8`, `V`, `N`, `F`,
  `Z0`/`Z1`, and Cereb's `?`), forwarding open/close/bit rate/counters to the node (section 3).
  A frame is answered `z`/`Z` when queued for the radio; kernel slcan ignores those.

### 2. Radio packet: CAN frame batches

A new `MSG_HUB_CAN_FRAMES` (0x39), the same layout both ways (PC -> node through the Hub, and
node -> PC), carried by the Hub verbatim inside a USB frame with the node's `node_index`:

```cpp
struct HubCanFramesPacket {
  PacketHeader header;   // 7 B; timestamp_us = the sender's micros() at flush
  uint16_t seq;          // per node and direction: gaps = lost batches
  uint8_t  count;        // frames in this batch
  uint8_t  flags;        // bit 0: each record carries a 2-byte timestamp (slcan Z1, ms 0-59999)
  uint8_t  records[239]; // packed, below
};
// record: info (bits 0-3 DLC, bit 4 extended ID, bit 5 remote), ID (2 bytes standard,
// 4 extended, little-endian), [timestamp, 2 bytes], data (DLC bytes; none for remote)
```

- A PiPER frame is 11 bytes (13 with a timestamp): **21 frames a packet** (18 with timestamps).
- **No protocol version change:** a new message type; older boards ignore it. Every packet
  carries the group like any other.
- Up to 250 bytes, not ESP-NOW v2's 1,470: a 1,470-byte packet is ~2 ms on air at 6 Mbps and
  would hold the other direction off for it, and the probe sized everything at 250.

### 3. Control: open, close, bit rate, counters

`MSG_HUB_CAN_CONTROL` (0x3A), PC -> node request and node -> PC reply, matched by a sequence
number and retried by the bridge like a raw relay request:

- requests: open (bit rate, listen-only), close, read counters, timestamps on/off;
- reply: status and the node's counters -- the wired bridge's set (`tx_rejected`,
  `tx_failed`, `rx_missed`, `bus_off_count`, TEC/REC, ...) plus the radio's: batches sent,
  batch sequence gaps seen each way, frames dropped for a full radio queue.
- The bridge's `?` merges them with its own (frames each way, PTY drops), so the same
  `test_can_slcan.py --counters`-style check works over the air.

### 4. Batching

- **Node, arm -> PC:** received frames go into a batch; it is sent when it is full (21 frames)
  or **1 ms after its first frame** (`kCanBatchWindowUs`, tunable). If the arm sends its
  feedback in bursts per control cycle, a 1 ms window collects a cycle into one or two packets:
  ~200-400 packets/s for PiPER, the probe's good shape. If it spreads frames evenly, the window
  gives ~1,000 packets/s of ~3 frames (the probe's worse shape) and wants widening: the PiPER
  day's `candump` timestamps (checklist step 8.3) tell which.
- **Bridge, PC -> node: send 0.3 ms after the batch's last frame, at most 1 ms after its
  first,** or when full (`--can-linger-ms`, or `canlinger <ms>` while running).
  - The bridge experiment wrote a cycle's five commands at once, and flushing when the PTY was
    drained sent them as one batch.
  - Real piper_sdk through kernel slcan writes each frame as it is sent. The PTY then drained
    between frames: 1.46 frames per batch, ~3.4 packets per cycle, and the Hub's per-node send
    queue (6) overflowed and dropped 0.3-0.5% of the batches.
  - With the 0.3 ms linger: 4.98 frames per batch, none lost.
  - The Hub forwards each USB frame as one ESP-NOW packet, no re-batching.
- Expected one-way latency: batch window (<= 1 ms, node side only) + air (~0.5 ms) + USB and
  bridge (~1 ms): **about 2-3 ms**, against ~1.7 ms wired. To be measured, not promised.

### 5. Loss, order and timing

- **Unicast with ESP-NOW's own MAC retries; no retransmission above that.** A batch still lost
  is gone: a late joint command is worse than a missing one (the next 5 ms cycle replaces it),
  and late feedback is stale. Sequence gaps are counted both ways.
- **Order kept:** one sender queue per direction, batches in sequence; the receiver drops a
  batch older than the last it applied (a MAC retry can't reorder ESP-NOW unicast, but a
  channel hop could replay).
- **Queues bounded and dropping the oldest:** if the radio falls behind (interference, a hop),
  the node drops whole old batches rather than sending a backlog the arm would act on late.
  Bound: 20 ms of traffic (`kCanMaxQueueAgeMs`), counted.
- **Commands are never generated on the node.** It forwards what the PC sends and nothing else.

### 6. Link loss and safety

- **The node keeps the CAN channel open when the Hub goes quiet:** closing it would leave the
  arm alone on the bus with no ACKs, and the arm's own error handling would take over. Frames
  from the arm are dropped (counted) until the Hub is back.
- **No command is replayed or synthesized:** with no commands, PiPER holds its position,
  enabled (measured on S-V1.7-3); DaMiao/RobStride behavior to be checked when they come.
- **Channel hops** (the wireless node follows the Hub): about a second of loss each. The node
  doesn't hop while the Hub's announces keep arriving, as today.
- A PC-side watchdog (stop commanding if feedback stops) belongs to the application.

### 7. Node and settings

- `node_mode` wireless with `motor_bus` CAN runs wireless CAN (today: every bus idle); the
  dashboard stops refusing that combination.
- `can_bitrate` is the default until the PC sends `Sn`, as in wired mode.
- The node registers with the Hub as today, with device type `DEVICE_CAN_BUS` (0x10), so the
  bridge offers slcan, not servo bytes. No packet layout changes; older bridges show it as an
  unknown device type.

## First results (2026-10-29, no arm)

The rig in the testing plan below, with:
- the bare C5 Hub;
- node A, the C5 carrier (38:44, wireless CAN, 2.4 GHz channel 1, 6 Mbps);
- board B, the C3 carrier (wired CAN under `slcand` as `can0`);
- about 30 cm apart; `host/tests/hardware/test_wireless_can.py /tmp/cereb/can-BBA8 can0`.

- **Commands, frames both ways byte for byte (17 kinds, standard/extended/remote, lengths
  0-8), timestamps:** all pass.
- **Load at PiPER's rate, 30 s:**

  | Direction | Lost | One-way latency median / p99 / max |
  |---|---|---|
  | PC -> bus, 1,000 frames/s | 0 of 30,000 | 2.1 / 5.2-6.8 / 17-32 ms |
  | bus -> PC, 3,040 frames/s | 14-20 of 91,200 (2-3 batches), counted | 3.2 / 6.3-6.5 / 25-33 ms |

  - The PC's five commands per cycle went as one batch every time (6,000 batches for 6,000
    cycles), as the bridge experiment predicted.
  - Latency is from the sending program to the receiving program. It includes board B's wired
    path (~1.7 ms median, Phase 1), so wireless CAN adds about 0.4 ms (to the bus) and 1.5 ms
    (to the PC) to it.
  - About 8 of B's 91,200 frames never reached the bus: bursts into B's USB port (Phase 1's
    known limit), not the radio.
- **Node batch window** (10 s each, arm to PC):

  | Window | Batches per 5 ms cycle | Median / p99 |
  |---|---|---|
  | 1 ms | 2.35-2.5 | 3.2 / 6.2-6.8 ms |
  | 2 ms | 1.9 | 3.4 / 7.5 ms |
  | 3 ms | 1.1 | 4.5 / 8.1 ms |

  - A 14-20 frame burst takes 1.7-2.4 ms on a 1 Mbit/s bus, so a 1 ms window splits it in two
    or three: ~500 packets/s per arm, a third of 6 Mbps's ~1,550.
  - **Kept 1 ms for the lowest latency.** Build with `-D CEREB_CAN_BATCH_WINDOW_US=3000` for
    fewer packets, e.g. several arms on one Hub. To revisit with PiPER's real timing.
- **piper_sdk through the radio** (`test_piper_sdk.py /tmp/cereb/can-BBA8 can0 --channel can_w
  --interface socketcan --fake-interface socketcan`, the fake PiPER on board B's `can0`):
  - flushing as soon as the PTY was drained, 50 and 92 of 20,000 commands were lost (the Hub's
    queue, above);
  - with the 0.3 ms linger, all checks pass: 20,000 of 20,000 commands, one batch per cycle,
    feedback 3,040 frames/s and joints at 200 Hz, as wired.
- **30 min soak, piper_sdk through the radio** (2026-10-29/30, 0.3 ms linger; the fake PiPER
  opening board B's port directly):
  - piper_sdk's checks all pass: joints at 200 Hz, feedback 3,040 frames/s, J1 at most 0.63 deg
    behind the command, settles on the last one; rates steady minute by minute.
  - **Commands:** 1,799,995 of 1,800,013 reached the arm. The 18 lost were 4 batches dropped by
    the Hub's per-node send queue (6 packets), twice in 30 min; none were lost in the air.
  - **Feedback:** 5,484,026 of 5,485,147 reached the PC. The 1,121 lost (0.02%) were ~161
    batches lost over the radio, counted as gaps.
  - **Board B:** every frame accounted for, no bad lines.
- **The first soak attempt stopped after a minute: board B (the C3), not wireless CAN.**
  - Its USB serial driver throws away the rest of a 64-byte USB packet when its RX buffer
    (512 bytes) is full, with no flow control to the PC.
  - With the fake arm's 3,040 frames/s coming in through slcand, a frame line cut down to its
    last hex digit read as `C`, slcan's close, and B's channel closed. B then refused 5.3 M
    frames.
  - **Fix:** native-USB boards now get an 8 KB RX buffer (`main.cpp`), and wired CAN's `?`
    counts `bad_lines`.
  - **Open question:** with B closed, nothing acknowledged the node's frames, yet the node
    counted no failed or dropped sends. Its status line should show TEC/REC and the bus state.
- **Not yet tested:**
  - 5 GHz;
  - a forced channel hop;
  - the Hub unplugged;
  - two CAN nodes on one Hub.

## Testing plan (no arm)

The rig: Hub (bare C5) on the PC; node A (C5 or C3 carrier, wireless CAN) J6 to J6 with board B
(carrier in wired CAN mode, the fake PiPER on its USB). A real arm replaces B later.

1. **Unit tests:** the batch encoder/decoder and the bridge's slcan emulation (native and
   Python).
2. **Frames both ways:** `test_can_slcan.py` against the bridge's PTY (it speaks slcan) and B's
   port: commands, frames byte for byte, bit rates, listen-only.
3. **Load and latency:** the same test's PiPER-rate load, host-to-host latency through the
   radio (median, p99, max), every frame accounted for (sequence gaps, counters).
4. **piper_sdk:** `test_piper_sdk.py` with `--channel can_left` (slcand on the PTY) and the fake
   PiPER on B; then the 30 min soak.
5. **Radio conditions:** 2.4 vs 5 GHz; a forced channel hop mid-run (frames resume, nothing
   stale delivered); the Hub unplugged for 5 s (node keeps the bus open, drops and counts).
6. **Then the PiPER,** after Phase 1's day with it: read-only first, as in its checklist.

## Decisions for the user

1. **PC side:** the bridge's slcan PTY (section 1), not slcan on the Hub's own port.
   **Decided 2026-10-29.**
2. **Loss:** no retransmission above ESP-NOW's MAC retries; counted (section 5).
3. **Batching:** the node sends 1 ms after a batch's first frame, or full; the bridge 0.3 ms
   after a batch's last frame (at most 1 ms after its first), or full (section 4).
4. **Several nodes per Hub:** yes, one PTY and one SocketCAN interface each (falls out of 1).
   **Decided 2026-10-29.**
